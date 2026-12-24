/*
  Blind Stick v3 - ESP32, with its own server and dashboard

  Three parts, so that a slow network can never delay a warning:
    safetyTask  sensors, buttons, buzzer, vibration motor      (core 1, high priority)
    netTask     Wi-Fi, live data, events, family's commands    (core 0)
    loop()      GPS, voice, clock                              (core 1)
  They share data only through `S`, protected by sMux.

  Put your credentials in secrets.h. Tune in config.h or on the dashboard.
*/
#include "secrets.h"
#include "config.h"
#include "logic.h"

#include <WiFi.h>
#include <WiFiMulti.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <Preferences.h>
#include <TinyGPS++.h>
#include <Adafruit_VL53L0X.h>
#include <Wire.h>
#include <RTClib.h>
#include <DFRobotDFPlayerMini.h>
#include <time.h>

// ---------------------------------------------------------------- shared state
struct Settings { int obstacleCm = DEF_OBSTACLE_CM, dropMm = DEF_DROP_MM, waterDelta = DEF_WATER_DELTA, volume = DEF_VOLUME, version = 0; };
struct State {
  float cm = -1;               // -1 = no echo (nothing in range)
  int mm = -1;                 // -1 = no ground seen
  int flame = 4095, soil = 0, soilDry = 0;
  bool tofOk = false, obstacle = false, drop = false, fire = false, water = false;
  Hazard hazard = HZ_NONE;
  bool hasFix = false;         // values below are exactly what the GPS module reports
  double lat = 0, lng = 0;
  float speed = -1, altitude = -9999, course = -1, hdop = -1;
  uint32_t fixAt = 0, sats = 0;
  char utc[32] = "";
  bool clockOk = false, voiceOk = false;
  Settings cfg;
};
// Something the family should see. Kept until the server confirms it.
struct StickEvent { char type[10]; uint32_t at; uint32_t number; bool hasPos; double lat, lng; };

State S;
portMUX_TYPE sMux = portMUX_INITIALIZER_UNLOCKED;

State snapshot() {
  portENTER_CRITICAL(&sMux);
  State c = S;
  portEXIT_CRITICAL(&sMux);
  return c;
}
#define UPDATE_STATE(code) do { portENTER_CRITICAL(&sMux); code; portEXIT_CRITICAL(&sMux); } while (0)

QueueHandle_t signalQ;               // -> safetyTask: beeps to play
QueueHandle_t eventQ;                // -> netTask: events to deliver
QueueHandle_t voiceQ;                // -> loop: tracks to speak
volatile bool timeRequested = false; // safetyTask -> loop
volatile bool pushNow = false;       // send without waiting for the next period
uint32_t bootId;

// ---------------------------------------------------------------- devices
Adafruit_VL53L0X lox;
RTC_DS3231 rtc;
TinyGPSPlus gps;
HardwareSerial gpsSerial(2), mp3Serial(1);
DFRobotDFPlayerMini mp3;
WiFiMulti wifiMulti;
Preferences prefs;
bool rtcOk = false, mp3Ok = false, voiceWarnings = false;

void beep(Signal s) { xQueueSend(signalQ, &s, 0); }

void addEvent(const char *type) {
  static uint32_t counter = 0;       // called from safetyTask only
  State s = snapshot();
  StickEvent e = {};
  strlcpy(e.type, type, sizeof e.type);
  e.at = millis();
  e.number = ++counter;
  e.hasPos = s.hasFix;
  e.lat = s.lat;
  e.lng = s.lng;
  xQueueSend(eventQ, &e, 0);
  pushNow = true;
}

// ================================================================ safety part
struct Button {
  uint8_t pin;
  bool stable = false, last = false;
  uint32_t changed = 0;
  explicit Button(uint8_t p) : pin(p) {}
  bool pressed(uint32_t now) {       // true once per press
    bool raw = digitalRead(pin) == LOW;
    if (raw != last) { last = raw; changed = now; }
    if (raw != stable && now - changed >= 40) { stable = raw; return stable; }
    return false;
  }
};

int readAdc(uint8_t pin) {           // average of 8, the ESP32 ADC is noisy
  int sum = 0;
  for (int i = 0; i < 8; i++) sum += analogRead(pin);
  return sum / 8;
}

float readUltrasonic() {
  digitalWrite(TRIG_PIN, LOW);  delayMicroseconds(2);
  digitalWrite(TRIG_PIN, HIGH); delayMicroseconds(10);
  digitalWrite(TRIG_PIN, LOW);
  unsigned long us = pulseIn(ECHO_PIN, HIGH, 25000);   // about 4 m
  return us == 0 ? -1 : us * 0.0343f / 2;
}

bool startTof() {
  return lox.begin() && lox.startRangeContinuous(50);
}

// Step list of on/off times in ms, 0 ends it.
const uint16_t *signalSteps(Signal s) {
  static const uint16_t ready[]  = {100, 0};
  static const uint16_t fault[]  = {600, 300, 600, 300, 600, 0};
  static const uint16_t heard[]  = {800, 0};
  static const uint16_t sent[]   = {100, 100, 100, 100, 100, 0};
  static const uint16_t help[]   = {150, 100, 150, 100, 700, 0};
  static const uint16_t ring[]   = {400, 200, 400, 200, 400, 200, 400, 200, 400, 200, 400, 200, 400, 200, 400, 0};
  static const uint16_t noTime[] = {300, 150, 300, 0};
  switch (s) {
    case SIG_READY:     return ready;
    case SIG_FAULT:     return fault;
    case SIG_SOS_HEARD: return heard;
    case SIG_SOS_SENT:  return sent;
    case SIG_HELP:      return help;
    case SIG_RING:      return ring;
    default:            return noTime;
  }
}

// Reports a hazard when it starts, at most once per 10 s for each kind.
void reportHazard(Hazard h, uint32_t now) {
  static uint32_t last[5] = {0};
  static const char *names[5] = {"", "water", "obstacle", "drop", "fire"};
  if (h == HZ_NONE || (last[h] && now - last[h] < 10000)) return;
  last[h] = now;
  addEvent(names[h]);
  if (voiceWarnings) { uint8_t track = 76 + h; xQueueSend(voiceQ, &track, 0); }
}

void safetyTask(void *) {
  Debounce dObstacle(2, 3), dDrop(3, 3), dFire(3, 5), dWater(5, 5);
  Button sosBtn(SOS_PIN), timeBtn(TIME_PIN);
  ObstacleBeeper obstacleBeeper;

  bool tofOk = startTof();
  if (!tofOk) Serial.println("VL53L0X not found - hole detection is OFF");
  beep(tofOk ? SIG_READY : SIG_FAULT);
  addEvent("boot");
  if (!tofOk) addEvent("tof_lost");

  int dry = 0;                       // the tip must be dry at power-on
  for (int i = 0; i < 16; i++) { dry += readAdc(SOIL_PIN); delay(10); }
  dry /= 16;
  UPDATE_STATE(S.soilDry = dry; S.tofOk = tofOk);

  uint32_t lastSlow = 0, tofSeen = millis(), tofRetry = millis();
  uint8_t tofErrors = 0;
  Hazard shown = HZ_NONE;
  uint32_t hazardAt = 0;
  const uint16_t *steps = nullptr;
  uint32_t stepAt = 0;
  bool stepOn = false;
  float cm = -1;
  Settings cfg = snapshot().cfg;

  for (;;) {
    uint32_t now = millis();

    // --- buttons ---
    if (sosBtn.pressed(now)) { addEvent("sos"); beep(SIG_SOS_HEARD); }
    if (timeBtn.pressed(now)) timeRequested = true;

    // --- hole / step (ToF, about 20 Hz) ---
    if (tofOk) {
      if (lox.isRangeComplete()) {
        uint16_t mm = lox.readRangeResult();
        uint8_t st = lox.readRangeStatus();
        if (mm == 0xFFFF && st != 4) {
          tofErrors++;                              // I2C error, not a distance
        } else {
          tofErrors = 0;
          tofSeen = now;
          bool valid = st == 0;
          bool drop = dDrop.update(!valid || mm > cfg.dropMm);
          UPDATE_STATE(S.mm = valid ? mm : -1; S.drop = drop);
        }
      }
      if (tofErrors > 5 || now - tofSeen > 1000) {  // sensor went away: tell the user
        tofOk = false;
        tofErrors = 0;
        tofRetry = now;
        dDrop.reset();
        UPDATE_STATE(S.tofOk = false; S.mm = -1; S.drop = false);
        beep(SIG_FAULT);
        addEvent("tof_lost");
      }
    } else if (now - tofRetry > 10000) {
      tofOk = startTof();
      tofRetry = tofSeen = millis();
      if (tofOk) { UPDATE_STATE(S.tofOk = true); beep(SIG_READY); }
    }

    // --- obstacle, fire, water (10 Hz) ---
    if (now - lastSlow >= 100) {
      lastSlow = now;
      cfg = snapshot().cfg;
      cm = readUltrasonic();
      int flame = readAdc(FLAME_PIN), soil = readAdc(SOIL_PIN);
      bool ob = dObstacle.update(cm >= 0 && cm < cfg.obstacleCm);
      bool fi = dFire.update(flame < FLAME_RAW);
      bool wa = dWater.update(isWet(soil, dry, cfg.waterDelta));
      UPDATE_STATE(S.cm = cm; S.flame = flame; S.soil = soil;
                   S.obstacle = ob; S.fire = fi; S.water = wa);
    }

    // --- buzzer + motor ---
    now = millis();
    Hazard h = topHazard(dFire.active, dDrop.active, dObstacle.active, dWater.active);
    if (h != shown) {
      shown = h;
      hazardAt = now;
      if (h == HZ_OBSTACLE) obstacleBeeper.start(now);
      UPDATE_STATE(S.hazard = h);
      reportHazard(h, now);
    }

    if (!steps) {
      Signal s;
      if (xQueueReceive(signalQ, &s, 0) == pdTRUE) {
        steps = signalSteps(s);
        stepAt = now;
        stepOn = true;
      }
    } else if (now - stepAt >= *steps) {
      stepAt = now;
      stepOn = !stepOn;
      if (*++steps == 0) steps = nullptr;
    }

    bool out;
    if (steps) out = stepOn;
    else if (shown == HZ_OBSTACLE) out = obstacleBeeper.update(now, cm < 0 ? cfg.obstacleCm : cm, cfg.obstacleCm);
    else out = hazardPattern(shown, now - hazardAt);
    digitalWrite(BUZZER_PIN, out);
    digitalWrite(VIBRATOR_PIN, out);

    vTaskDelay(pdMS_TO_TICKS(10));
  }
}

// ================================================================ network part
StickEvent waiting[24];                   // events the server has not confirmed yet, oldest first
int waitingCount = 0;

void collectEvents() {
  StickEvent e;
  while (xQueueReceive(eventQ, &e, 0) == pdTRUE) {
    if (waitingCount == 24) {        // full: drop the oldest that is not an SOS
      int k = 0;
      while (k < 23 && !strcmp(waiting[k].type, "sos")) k++;
      memmove(&waiting[k], &waiting[k + 1], (23 - k) * sizeof(StickEvent));
      waitingCount--;
    }
    waiting[waitingCount++] = e;
  }
}

String eventId(const StickEvent &e) { return String(bootId, HEX) + "-" + String(e.number); }

void applySettings(JsonObjectConst c) {
  if (c.isNull() || c["version"].as<int>() == snapshot().cfg.version) return;
  Settings n;
  n.obstacleCm = constrain(c["obstacle_cm"] | DEF_OBSTACLE_CM, 10, 200);
  n.dropMm     = constrain(c["drop_mm"] | DEF_DROP_MM, 50, 1000);
  n.waterDelta = constrain(c["water_delta"] | DEF_WATER_DELTA, 100, 3500);
  n.volume     = constrain(c["volume"] | DEF_VOLUME, 0, 30);
  n.version    = c["version"] | 0;
  UPDATE_STATE(S.cfg = n);
  prefs.putBytes("cfg", &n, sizeof n);
}

// One exchange with the server. Returns true if the server confirmed it.
bool push(HTTPClient &http, NetworkClient &client) {
  static int lastRtt = -1;
  static uint32_t cmdDone = 0;
  State s = snapshot();
  uint32_t now = millis();

  JsonDocument d;
  d["fw"] = FW_VERSION;
  d["up"] = now / 1000;
  if (s.cm >= 0) d["cm"] = roundf(s.cm * 10) / 10;
  if (s.mm >= 0) d["mm"] = s.mm;
  d["tof_ok"] = s.tofOk;
  d["flame"] = s.flame;
  d["soil"] = s.soil;
  d["dry"] = s.soilDry;
  d["obstacle"] = s.obstacle;
  d["drop"] = s.drop;
  d["fire"] = s.fire;
  d["water"] = s.water;
  d["hazard"] = (int)s.hazard;
  d["clock_ok"] = s.clockOk;
  d["voice_ok"] = s.voiceOk;
  d["rssi"] = WiFi.RSSI();
  if (lastRtt >= 0) d["rtt"] = lastRtt;
  d["cmd_done"] = cmdDone;
  JsonObject g = d["gps"].to<JsonObject>();
  g["sats"] = s.sats;
  if (s.hdop >= 0) g["hdop"] = s.hdop;
  if (s.utc[0]) g["utc"] = s.utc;
  if (s.hasFix) {
    g["lat"] = serialized(String(s.lat, 7));
    g["lng"] = serialized(String(s.lng, 7));
    g["age"] = (now - s.fixAt) / 1000;
    if (s.speed >= 0) g["speed"] = s.speed;
    if (s.altitude > -9999) g["alt"] = s.altitude;
    if (s.course >= 0) g["course"] = s.course;
  }
  int sending = min(waitingCount, 20);
  JsonArray ev = d["events"].to<JsonArray>();
  for (int i = 0; i < sending; i++) {
    JsonObject e = ev.add<JsonObject>();
    e["id"] = eventId(waiting[i]);
    e["type"] = waiting[i].type;
    e["ago"] = (now - waiting[i].at) / 1000;
    if (waiting[i].hasPos) {
      e["lat"] = serialized(String(waiting[i].lat, 7));
      e["lng"] = serialized(String(waiting[i].lng, 7));
    }
  }
  String body;
  serializeJson(d, body);

  if (!http.begin(client, SERVER_URL)) return false;
  http.setReuse(true);
  http.setConnectTimeout(5000);
  http.setTimeout(8000);
  http.addHeader("Content-Type", "application/json");
  http.addHeader("X-Device-Key", DEVICE_KEY);
  uint32_t t0 = millis();
  int code = http.POST(body);
  String reply = code == 200 ? http.getString() : String();
  int rtt = millis() - t0;
  http.end();
  if (code != 200) {
    Serial.printf("Server: %d %s\n", code, code < 0 ? HTTPClient::errorToString(code).c_str() : "");
    return false;
  }
  JsonDocument r;
  if (deserializeJson(r, reply) || !r["ok"].as<bool>()) return false;
  lastRtt = rtt;

  // Remove only the events that the server says it has stored
  for (JsonVariantConst id : r["stored"].as<JsonArrayConst>()) {
    for (int i = 0; i < waitingCount; i++) {
      if (eventId(waiting[i]) != id.as<const char *>()) continue;
      if (!strcmp(waiting[i].type, "sos")) beep(SIG_SOS_SENT);
      memmove(&waiting[i], &waiting[i + 1], (waitingCount - i - 1) * sizeof(StickEvent));
      waitingCount--;
      break;
    }
  }
  applySettings(r["cfg"]);
  JsonObjectConst cmd = r["cmd"];
  if (!cmd.isNull() && cmd["id"].as<uint32_t>() > cmdDone) {
    cmdDone = cmd["id"];
    const char *what = cmd["do"] | "";
    if (!strcmp(what, "ring")) beep(SIG_RING);
    if (!strcmp(what, "help_coming")) {
      beep(SIG_HELP);
      if (voiceWarnings) { uint8_t track = 81; xQueueSend(voiceQ, &track, 0); }
    }
  }
  return true;
}

void netTask(void *) {
  static const char *const nets[][2] = WIFI_NETWORKS;
  for (auto &n : nets) wifiMulti.addAP(n[0], n[1]);
  WiFi.mode(WIFI_STA);

  bool https = !strncmp(SERVER_URL, "https:", 6);
  static NetworkClientSecure secure;
  static NetworkClient plain;
  static HTTPClient http;
  if (https) secure.useBuiltinCACertBundle();   // checks that it is really your server
  bool up = false;
  uint32_t last = 0;
  int failures = 0;

  for (;;) {
    collectEvents();
    if (wifiMulti.run(8000) != WL_CONNECTED) {
      if (up) Serial.println("Wi-Fi lost. Warnings keep working; events are saved.");
      up = false;
      vTaskDelay(pdMS_TO_TICKS(2000));
      continue;
    }
    if (!up) {
      up = true;
      failures = 0;
      Serial.println("Wi-Fi: " + WiFi.SSID());
      configTime(TZ_OFFSET_SEC, 0, "pool.ntp.org", "time.google.com");
    }
    // The clock must be right before certificates can be checked
    bool ready = !https || time(nullptr) > 1700000000;
    uint32_t gap = failures ? min(3000 * failures, 15000) : PUSH_MS;
    if (ready && (millis() - last >= gap || (pushNow && !failures))) {
      pushNow = false;
      last = millis();
      collectEvents();
      failures = push(http, https ? secure : plain) ? 0 : failures + 1;
      if (waitingCount && !failures) pushNow = true;    // more events left to deliver
    }
    vTaskDelay(pdMS_TO_TICKS(50));
  }
}

// ================================================================ clock + voice
bool systemTime(struct tm &t) {      // valid only after a real NTP sync
  time_t now = time(nullptr);
  if (now < 1700000000) return false;
  localtime_r(&now, &t);
  return true;
}

void syncRtc() {                     // NTP -> DS3231, first sync then hourly
  static uint32_t last = 0;
  static bool done = false;
  if (done && millis() - last < 3600000UL) return;
  struct tm t;
  if (!systemTime(t)) return;
  done = true;
  last = millis();
  if (rtcOk) rtc.adjust(DateTime(t.tm_year + 1900, t.tm_mon + 1, t.tm_mday, t.tm_hour, t.tm_min, t.tm_sec));
  UPDATE_STATE(S.clockOk = true);
}

bool currentTime(int &h, int &m) {
  if (rtcOk && !rtc.lostPower()) {
    DateTime n = rtc.now();
    if (n.isValid()) { h = n.hour(); m = n.minute(); return true; }
  }
  struct tm t;
  if (!systemTime(t)) return false;
  h = t.tm_hour;
  m = t.tm_min;
  return true;
}

void serviceVoice() {
  static const uint16_t waitMs[4] = {700, 700, 800, 500};
  static uint8_t tracks[4], count = 0, pos = 0;
  static uint32_t nextAt = 0;
  static int volume = -1;
  if (!mp3Ok) {
    if (timeRequested) { timeRequested = false; beep(SIG_NO_TIME); }
    return;
  }
  int wanted = snapshot().cfg.volume;
  if (wanted != volume) { volume = wanted; mp3.volume(volume); }

  uint8_t warning;
  if (xQueueReceive(voiceQ, &warning, 0) == pdTRUE) {   // a warning interrupts the time
    count = pos = 0;
    mp3.play(warning);
    nextAt = millis() + 1500;
    return;
  }
  bool idle = (int32_t)(millis() - nextAt) >= 0;
  if (timeRequested) {
    timeRequested = false;
    if (pos >= count) {              // ignore presses while already speaking
      int h, m;
      if (currentTime(h, m)) { count = timeTracks(h, m, tracks); pos = 0; }
      else beep(SIG_NO_TIME);
    }
  }
  if (pos < count && idle) {
    mp3.play(tracks[pos]);
    nextAt = millis() + waitMs[pos];
    pos++;
  }
}

// ================================================================ GPS
void serviceGps() {
  while (gpsSerial.available()) gps.encode(gpsSerial.read());
  if (gps.location.isUpdated() && gps.location.isValid()) {
    double la = gps.location.lat(), ln = gps.location.lng();
    UPDATE_STATE(S.lat = la; S.lng = ln; S.fixAt = millis(); S.hasFix = true);
  }
  static uint32_t last = 0;
  if (millis() - last < 500) return;
  last = millis();
  uint32_t sats = gps.satellites.isValid() && gps.satellites.age() < 5000 ? gps.satellites.value() : 0;
  float speed = gps.speed.isValid() ? gps.speed.kmph() : -1;
  float alt = gps.altitude.isValid() ? gps.altitude.meters() : -9999;
  float course = gps.course.isValid() ? gps.course.deg() : -1;
  float hdop = gps.hdop.isValid() ? gps.hdop.hdop() : -1;
  char utc[32] = "";
  if (gps.date.isValid() && gps.time.isValid() && gps.date.year() > 2020 && gps.time.age() < 5000)
    snprintf(utc, sizeof utc, "%04u-%02u-%02uT%02u:%02u:%02uZ", gps.date.year(), gps.date.month(), gps.date.day(),
             gps.time.hour(), gps.time.minute(), gps.time.second());
  UPDATE_STATE(S.sats = sats; S.speed = speed; S.altitude = alt; S.course = course; S.hdop = hdop; memcpy(S.utc, utc, sizeof utc));
}

// ================================================================ setup / loop
void setup() {
  Serial.begin(115200);
  pinMode(TRIG_PIN, OUTPUT);
  pinMode(ECHO_PIN, INPUT);
  pinMode(BUZZER_PIN, OUTPUT);
  pinMode(VIBRATOR_PIN, OUTPUT);
  digitalWrite(BUZZER_PIN, LOW);
  digitalWrite(VIBRATOR_PIN, LOW);
  pinMode(SOS_PIN, INPUT_PULLUP);
  pinMode(TIME_PIN, INPUT_PULLUP);

  bootId = esp_random();
  prefs.begin("stick");
  Settings saved;
  if (prefs.getBytesLength("cfg") == sizeof saved && prefs.getBytes("cfg", &saved, sizeof saved)) UPDATE_STATE(S.cfg = saved);

  Wire.begin(I2C_SDA, I2C_SCL);
  Wire.setTimeOut(50);
  rtcOk = rtc.begin();
  if (!rtcOk) Serial.println("DS3231 not found - will use internet time");
  bool clockOk = rtcOk && !rtc.lostPower();
  UPDATE_STATE(S.clockOk = clockOk);

  signalQ = xQueueCreate(8, sizeof(Signal));
  eventQ = xQueueCreate(16, sizeof(StickEvent));
  voiceQ = xQueueCreate(2, sizeof(uint8_t));

  // Warnings start first, before Wi-Fi and the slow DFPlayer start-up
  xTaskCreatePinnedToCore(safetyTask, "safety", 8192, nullptr, 3, nullptr, 1);

  gpsSerial.setRxBufferSize(2048);
  gpsSerial.begin(9600, SERIAL_8N1, GPS_RX_PIN, GPS_TX_PIN);
  xTaskCreatePinnedToCore(netTask, "net", 16384, nullptr, 1, nullptr, 0);

  mp3Serial.begin(9600, SERIAL_8N1, MP3_RX_PIN, MP3_TX_PIN);
  mp3Ok = mp3.begin(mp3Serial);
  if (mp3Ok) {
    delay(200);
    voiceWarnings = mp3.readFileCounts() >= 81;   // spoken warnings only if tracks 77-81 exist
  } else {
    Serial.println("DFPlayer not found - no voice");
  }
  UPDATE_STATE(S.voiceOk = mp3Ok);
}

void loop() {
  serviceGps();
  serviceVoice();
  syncRtc();
  delay(5);
}
