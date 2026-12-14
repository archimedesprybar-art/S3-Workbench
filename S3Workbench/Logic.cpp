#include "Logic.h"

static unsigned termsUsed(LogicOp op) {
  return op == NoCondition ? 0 : op == One ? 1 : 2;
}

const char* buildLogicPlan(const Layout& layout, LogicPlan& next) {
  memset(&next, 0, sizeof(next));
  bool exists[49]{}, ready[49]{};
  exists[0] = ready[0] = true;  // The debounced onboard BOOT button.
  unsigned remaining = 0;
  for (int i = 0; i < layout.count; ++i) {
    const Control& c = layout.controls[i];
    const OutputRule& r = layout.rules[c.pin];
    exists[c.pin] = true;
    next.modes[c.pin] = c.mode;
    if (!r.gate.op && !r.drive.op) { ready[c.pin] = true; continue; }
    if (!isOutput(c.mode) || r.gate.op > Exclusive || r.drive.op > Exclusive ||
        (r.drive.op && (c.mode == Momentary || !r.percent || r.percent > 100)))
      return "Invalid rule for this output.";
    ++remaining;
  }
  while (remaining) {
    const auto before = remaining;
    for (int i = 0; i < layout.count; ++i) {
      const uint8_t pin = layout.controls[i].pin;
      if (ready[pin]) continue;
      const OutputRule& rule = layout.rules[pin];
      bool dependenciesReady = true;
      for (const Condition* cond : {&rule.gate, &rule.drive}) {
        for (unsigned j = 0; j < termsUsed(cond->op); ++j) {
          const auto& t = cond->terms[j];
          if (t.pin >= 49 || !exists[t.pin] || t.negate > 1) return "Select an existing logic source.";
          if (next.modes[t.pin] != Analog && next.modes[t.pin] != Touch && t.above)
            return "Only analog and touch inputs use thresholds.";
          next.source[t.pin] = true;
          if (!ready[t.pin]) dependenciesReady = false;
        }
      }
      if (!dependenciesReady) continue;
      next.outputs[next.count++] = {pin, rule};
      ready[pin] = true;
      --remaining;
    }
    if (before == remaining) return "This connection creates a logic feedback cycle.";
  }
  return nullptr;
}

bool evaluate(const Condition& c, const LogicSample samples[], bool whenEmpty) {
  if (c.op == NoCondition) return whenEmpty;
  bool values[2]{};
  for (unsigned i = 0; i < termsUsed(c.op); ++i) {
    const auto& t = c.terms[i];
    const auto& s = samples[t.pin];
    if (!s.valid) return false;
    values[i] = (s.value > t.above) != bool(t.negate);
  }
  switch (c.op) {
    case One: return values[0];
    case Both: return values[0] && values[1];
    case Either: return values[0] || values[1];
    case Exclusive: return values[0] != values[1];
    default: return false;
  }
}
