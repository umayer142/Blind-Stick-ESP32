// Decision logic only: no hardware access, so it can be tested on a PC.
#pragma once
#include <stdint.h>

enum Hazard : uint8_t { HZ_NONE, HZ_WATER, HZ_OBSTACLE, HZ_DROP, HZ_FIRE };

// Beep codes that are not hazards
enum Signal : uint8_t { SIG_NONE, SIG_READY, SIG_FAULT, SIG_SOS_HEARD, SIG_SOS_SENT, SIG_HELP, SIG_RING, SIG_NO_TIME };

// Needs `onCount` hits in a row to switch on and `offCount` misses to switch off.
struct Debounce {
  uint8_t onCount, offCount;
  uint8_t run = 0;
  bool active = false;
  Debounce(uint8_t on, uint8_t off) : onCount(on), offCount(off) {}
  bool update(bool hit) {
    if (hit == active) { run = 0; return active; }
    if (++run >= (active ? offCount : onCount)) { active = hit; run = 0; }
    return active;
  }
  void reset() { run = 0; active = false; }
};

// The most dangerous hazard wins.
inline Hazard topHazard(bool fire, bool drop, bool obstacle, bool water) {
  if (fire) return HZ_FIRE;
  if (drop) return HZ_DROP;
  if (obstacle) return HZ_OBSTACLE;
  if (water) return HZ_WATER;
  return HZ_NONE;
}

// Should buzzer + motor be on, `t` ms after this hazard started?
// Each hazard has its own rhythm, so the user can tell them apart.
// HZ_OBSTACLE is not here: ObstacleBeeper below handles it.
inline bool hazardPattern(Hazard h, uint32_t t) {
  switch (h) {
    case HZ_FIRE:                       // very fast, non-stop
      return t % 180 < 100;
    case HZ_DROP:                       // long pulses
      return t % 750 < 600;
    case HZ_WATER: {                    // two short beeps, long pause
      uint32_t p = t % 1500;
      return p < 120 || (p >= 240 && p < 360);
    }
    default:
      return false;
  }
}

// Parking-sensor style: the closer the obstacle, the shorter the pause.
inline uint32_t obstacleGapMs(float cm, float limitCm) {
  float x = cm / limitCm;
  if (x < 0) x = 0;
  if (x > 1) x = 1;
  return 80 + (uint32_t)(x * 520);
}

struct ObstacleBeeper {
  uint32_t edge = 0;
  bool on = false;
  void start(uint32_t now) { on = true; edge = now; }
  bool update(uint32_t now, float cm, float limitCm) {
    uint32_t hold = on ? 100 : obstacleGapMs(cm, limitCm);
    if (now - edge >= hold) { on = !on; edge = now; }
    return on;
  }
};

// Water is judged as a change from the dry value, so it works with probes
// whose reading rises when wet and with those whose reading falls.
inline bool isWet(int raw, int dry, int delta) {
  int d = raw - dry;
  return d > delta || d < -delta;
}

// Track list for "It is <hour> <minute | o'clock> <AM | PM>". Returns the count (4).
inline uint8_t timeTracks(int h24, int minute, uint8_t out[4]) {
  int h12 = h24 % 12;
  if (h12 == 0) h12 = 12;
  out[0] = 1;
  out[1] = 2 + (h12 - 1);
  out[2] = minute == 0 ? 14 : 15 + minute;
  out[3] = h24 < 12 ? 75 : 76;
  return 4;
}
