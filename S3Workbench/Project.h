#pragma once
#include "Logic.h"
#include "Plc.h"

namespace benchfile {
constexpr size_t maxBytes = 16384;
constexpr size_t maxName = 64;
struct Project {
  Layout layout{};
  String name, ladder;
};

bool printable(const char* text, size_t maxLength);
bool validControl(const Control& control, uint8_t rgb);
bool validLayout(const Layout& layout);
// Internal snapshots carry stable control IDs. Shared files use fresh IDs on open.
bool encode(const Layout& layout, const String& name, const String& ladder,
            bool internal, String& file);
const char* decode(const char* file, size_t length, bool internal,
                   Project& out, LogicPlan& logic, plc::Program& ladder);
}
