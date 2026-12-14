#pragma once

#include <Arduino.h>

// HW678 V0.0.0 front view. USB, serial, boot straps, and octal PSRAM
// remain available to the board while it is serving the workbench.
constexpr uint8_t benchPins[] = {
  4, 5, 6, 7, 15, 16, 17, 18, 8, 9, 10, 11, 12, 13, 14,
  1, 2, 42, 41, 40, 39, 38, 48, 47, 21
};
constexpr size_t capacity = sizeof(benchPins);
constexpr uint32_t leaseMs = 3000;
constexpr uint32_t layoutVersion = 3;
constexpr uint32_t pwmClockHz = 80000000;
constexpr uint32_t maxPwmHz = pwmClockHz / 4;  // Keep at least two duty bits.

enum Mode : uint8_t { Switch, Momentary, Pwm, Motor, Input, Analog, Touch };
constexpr const char* modes[] = {"switch", "momentary", "pwm", "motor", "input", "analog", "touch"};
inline bool isPwm(Mode mode) { return mode == Pwm || mode == Motor; }
inline bool isOutput(Mode mode) { return mode <= Motor; }
inline bool usablePin(int pin) {
  for (uint8_t p : benchPins) if (p == pin) return true;
  return false;
}

// Version 1 stored the frequency in 16 bits. Keep its exact on-flash layout
// readable when loading existing boards.
template <typename Frequency> struct SavedControl {
  uint32_t id;
  char name[41];
  Frequency hz;
  uint8_t pin;
  Mode mode;
  uint8_t stop, inverted, pull;  // pull: 0 floating, 1 up, 2 down
};
template <typename Frequency> struct SavedLayout {
  uint32_t version;
  uint8_t rgbPin, count;
  SavedControl<Frequency> controls[capacity];
};
using Control = SavedControl<uint32_t>;
enum LogicOp : uint8_t { NoCondition, One, Both, Either, Exclusive };
struct LogicTerm {
  uint8_t pin, negate;
  uint32_t above;
};
struct Condition {
  LogicOp op;
  LogicTerm terms[2];
};
struct OutputRule {
  Condition gate, drive;
  uint8_t percent;
};
struct LayoutV3 : SavedLayout<uint32_t> {
  OutputRule rules[49];  // Indexed by GPIO so reordering controls preserves wiring.
};
enum MotionMode : uint8_t { MotionOff, StepDir, Quadrature };
struct MotionBinding {
  MotionMode mode = MotionOff;
  uint8_t first = 0, second = 0;
  uint16_t rate = 100;
  uint32_t steps = 200;
  double stepsPerMm = 100;
  uint32_t accel = 0, decel = 0;  // Increments/s². Zero keeps legacy constant-speed behavior.
  bool uses(uint8_t pin) const { return mode != MotionOff && (pin == first || pin == second); }
};
constexpr uint32_t maxMotionRate = 1000, maxMotionSteps = 100000;
constexpr uint32_t maxMotionRamp = 1000000;
inline bool validMotion(const MotionBinding& m, uint8_t rgb) {
  return m.mode == MotionOff || ((m.mode == StepDir || m.mode == Quadrature) &&
         usablePin(m.first) && usablePin(m.second) && m.first != m.second &&
         m.first != rgb && m.second != rgb && m.rate && m.rate <= maxMotionRate &&
         m.steps && m.steps <= maxMotionSteps && m.stepsPerMm >= 0.001 && m.stepsPerMm <= 1000000 &&
         m.accel <= maxMotionRamp && m.decel <= maxMotionRamp);
}
struct Layout : LayoutV3 { MotionBinding motion; };
struct OutputState {
  int value = 0;  // PWM ticks for PWM outputs, logical level for switches.
  uint16_t dutySteps = 0;
  uint32_t timerHz = 0, requestedHz = 0;
  uint32_t owner = 0, lastSeen = 0;
  int channel = -1, timer = -1;
  bool inverted = false;
  int manual = 0;
  bool armed = false, gateOpen = true, triggered = false;
};
