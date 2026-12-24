// Everything you may want to tune lives here.
#pragma once

#define FW_VERSION "3.0"

// ---------- Pins (same wiring as before) ----------
#define TRIG_PIN      5
#define ECHO_PIN      18
#define FLAME_PIN     34   // <- HW-072 DO (LOW = flame, set the limit with its blue knob)
#define SOIL_PIN      35
#define BUZZER_PIN    23
#define VIBRATOR_PIN  19
#define SOS_PIN       25
#define TIME_PIN      4
#define I2C_SDA       21
#define I2C_SCL       22
#define GPS_RX_PIN    16   // <- GPS TX
#define GPS_TX_PIN    17   // -> GPS RX
#define MP3_RX_PIN    13   // <- DFPlayer TX
#define MP3_TX_PIN    14   // -> DFPlayer RX (1k in series)

// ---------- Warning limits ----------
// Start values. The dashboard can change them; the stick then remembers the new ones.
#define DEF_OBSTACLE_CM 40    // ultrasonic: closer than this = obstacle ahead
#define DEF_DROP_MM     200   // ToF (faces down): ground further than this = hole / step
#define DEF_WATER_DELTA 600   // soil probe: change from the dry value read at power-on
#define DEF_VOLUME      25    // voice, 0-30
#define FLAME_RAW       1000  // the module output is near 0 with a flame, near 4095 without

// ---------- Time ----------
#define TZ_OFFSET_SEC (6 * 3600)   // Bangladesh, UTC+6

// ---------- Network ----------
#define PUSH_MS       3000    // live data to the server
#define GPS_FRESH_MS  30000   // older than this = "last known" position
