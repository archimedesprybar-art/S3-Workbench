#pragma once
#include "Board.h"
#include <driver/gptimer.h>

// The Workbench mutex serializes commands. The timer ISR shares only pulse
// state, protected by pulseLock. Position follows emitted rising edges.
class MotionDrive {
public:
  bool begin();
  void bind(const MotionBinding& next);
  bool move(bool reverse, uint32_t steps, uint32_t rate, uint32_t client, bool fromPlc = false);
  const char* moveMm(double mm, bool absolute, uint32_t client);
  void zero();
  void stop(const char* reason);
  void checkLease(uint32_t now, uint32_t renewingClient = 0);
  bool moving() const { return owner || autonomous; }
  uint32_t revision = 1, sent = 0, requested = 0;
  int32_t position = 0;
  bool referenced = false;
  const char* status = "Idle";
private:
  static bool alarm(gptimer_handle_t, const gptimer_alarm_event_data_t*, void*);
  bool arm(uint64_t time);
  uint32_t interval(uint32_t index) const;
  uint32_t speed16(uint32_t halfStep) const;
  void sync();
  MotionBinding binding{};
  gptimer_handle_t timer = nullptr;
  portMUX_TYPE pulseLock = portMUX_INITIALIZER_UNLOCKED;
  uint32_t owner = 0, lastSeen = 0, limitRate = 0;
  int32_t origin = 0;
  bool backwards = false, autonomous = false;
  uint32_t emitted = 0;
  uint64_t deadline = 0, riseTime = 0;
  uint8_t phase = 0;
  bool running = false, high = false, timerError = false;
};
