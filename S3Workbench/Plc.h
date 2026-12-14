#pragma once
#include "Board.h"

namespace plc {
constexpr int maxTags = 24, maxRungs = 24;
enum Kind { Memory, Button, Boot, DigitalIn, AnalogIn, DigitalOut, PwmOut, Hertz, SignalValid, CaptureTime,
            MotionBusy, MotionDone, MotionSent };
enum Op { Coil, Latch, OnDelay, OffDelay, Rising, Count, Above, Verify, Trip, MoveForward, MoveReverse, MoveStop };
enum MotionRequest { NoMove, ForwardMove, ReverseMove, ConflictingMoves, HaltMove };
enum State { Stopped, Running, Fault };
struct Tag { char name[25]; Kind kind; uint8_t pin; uint32_t hz; };
struct Rung { Op op; uint8_t dest; int8_t contacts[4]; uint8_t aux; uint32_t param; };
struct Program {
  Tag tags[maxTags]; Rung rungs[maxRungs]; uint8_t nt, nr, probe;
  uint32_t lowHz, highHz, timeout;
  bool ownsMotion;
};
struct Block { uint32_t since; bool prev, timing, power; };
struct Machine {
  State state;
  uint32_t values[maxTags], pulses, periodUs, maxPeriodUs, execUs, maxExecUs, missed;
  Block blocks[maxRungs];
  bool pending, sampled, valid;
  uint32_t ticket, requestedAt, sampledAt;
  float measuredHz;
  MotionRequest motionRequest;
  uint32_t motionSteps;
  bool motionStarted;
  const char* reason;
};
inline bool physical(Kind k) { return k >= DigitalIn && k <= PwmOut; }
inline bool output(Kind k) { return k == DigitalOut || k == PwmOut; }
const char* parse(const String& text, Program& program);
void sampleMotion(const Program& p, Machine& m, bool busy, bool complete, uint32_t sent);
void step(const Program& program, Machine& machine, uint32_t now);
}
