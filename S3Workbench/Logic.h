#pragma once
#include "Board.h"

struct LogicPlan {
  struct Entry { uint8_t pin; OutputRule rule; };
  Entry outputs[capacity];
  uint8_t count;
  Mode modes[49];
  bool source[49];
};

struct LogicSample { uint32_t value; bool valid; };

// Assemble a dependency-ordered snapshot for the GPIO worker. An invalid edit
// can never partially change the running plan.
const char* buildLogicPlan(const Layout& layout, LogicPlan& next);
bool evaluate(const Condition& cond, const LogicSample samples[], bool whenEmpty);
