#include "Project.h"
#include <cJSON.h>
#include <cmath>
#include <memory>

namespace benchfile {
namespace {
using Json = std::unique_ptr<cJSON, decltype(&cJSON_Delete)>;
const cJSON* field(const cJSON* object, const char* key) {
  return cJSON_GetObjectItemCaseSensitive(object, key);
}
const char* stringField(const cJSON* object, const char* key) {
  const auto* item = field(object, key);
  return cJSON_IsString(item) ? item->valuestring : nullptr;
}
bool integer(const cJSON* item, uint32_t limit, uint32_t& result) {
  if (!cJSON_IsNumber(item)) return false;
  double n = item->valuedouble;
  if (!std::isfinite(n) || n < 0 || n > limit || std::floor(n) != n) return false;
  result = static_cast<uint32_t>(n);
  return true;
}

// Bound the parser's stack before handing a shared file to cJSON. Decoded NUL
// would otherwise truncate a C string and hide the remainder of a name or rung.
bool boundedJson(const char* text, size_t length) {
  unsigned depth = 0;
  bool inString = false;
  for (size_t i = 0; i < length; ++i) {
    char ch = text[i];
    if (!ch) return false;
    if (inString && ch == '\\') {
      if (++i == length || !text[i]) return false;
      if (length - i >= 5 && !memcmp(text + i, "u0000", 5)) return false;
    } else if (ch == '"') inString = !inString;
    else if (!inString && (ch == '{' || ch == '[')) {
      if (++depth > 5) return false;
    } else if (!inString && (ch == '}' || ch == ']')) {
      if (!depth) return false;
      --depth;
    }
  }
  return !inString && !depth;
}

bool uniqueKeys(const cJSON* object) {
  if (!cJSON_IsObject(object)) return false;
  if (cJSON_GetArraySize(object)>16) return false;
  for (const cJSON* a = object->child; a; a = a->next)
    for (const cJSON* b = a->next; b; b = b->next)
      if (!strcmp(a->string,b->string)) return false;
  return true;
}
bool readCondition(const cJSON* array, Condition& condition) {
  if (!cJSON_IsArray(array)) return false;
  uint32_t op;
  auto* item = array->child;
  if (!integer(item, Exclusive, op)) return false;
  condition.op = static_cast<LogicOp>(op);
  unsigned terms = op == NoCondition ? 0 : op == One ? 1 : 2;
  item = item->next;
  for (unsigned i = 0; i < terms; ++i) {
    uint32_t pin, negate, above;
    if (!integer(item, 48, pin) || !integer(item->next, 1, negate) ||
        !integer(item->next->next, UINT32_MAX, above)) return false;
    condition.terms[i] = {uint8_t(pin), uint8_t(negate), above};
    item = item->next->next->next;
  }
  return !item;
}
bool addCondition(cJSON* row, const char* name, const Condition& condition) {
  double values[7] = {double(condition.op)};
  unsigned terms = condition.op == NoCondition ? 0 : condition.op == One ? 1 : 2;
  for (unsigned i = 0; i < terms; ++i) {
    values[1+3*i] = condition.terms[i].pin;
    values[2+3*i] = condition.terms[i].negate;
    values[3+3*i] = condition.terms[i].above;
  }
  Json array(cJSON_CreateDoubleArray(values, 1+3*terms), cJSON_Delete);
  if (!array || !cJSON_AddItemToObject(row, name, array.get())) return false;
  array.release();
  return true;
}
}

bool printable(const char* text, size_t maxLength) {
  if (!text || !*text || strlen(text) > maxLength) return false;
  for (; *text; ++text) if (static_cast<uint8_t>(*text) < 32) return false;
  return true;
}
bool validControl(const Control& c, uint8_t rgb) {
  return c.id && c.name[0] && memchr(c.name, 0, sizeof(c.name)) &&
         usablePin(c.pin) && c.pin != rgb && c.mode <= Touch &&
         (c.mode != Analog || c.pin <= 10) && (c.mode != Touch || c.pin <= 14) &&
         c.hz >= 50 && c.hz <= maxPwmHz && c.stop <= 1 && c.inverted <= 1 &&
         c.pull <= 2 && (c.mode != Momentary || c.stop);
}
bool validLayout(const Layout& l) {
  if (l.version != layoutVersion || l.count > capacity || (l.rgbPin != 38 && l.rgbPin != 48) ||
      !validMotion(l.motion,l.rgbPin)) return false;
  for (int i = 0; i < l.count; ++i) {
    if (!validControl(l.controls[i],l.rgbPin) || l.motion.uses(l.controls[i].pin)) return false;
    for (int j = 0; j < i; ++j)
      if (l.controls[i].pin == l.controls[j].pin || l.controls[i].id == l.controls[j].id) return false;
  }
  return true;
}

bool encode(const Layout& layout, const String& name, const String& ladder, bool internal, String& file) {
  const auto& m = layout.motion;
  const int version=m.mode==MotionOff ? 1 : (m.accel || m.decel || m.stepsPerMm!=100) ? 3 : 2;
  Json root(cJSON_CreateObject(), cJSON_Delete);
  if (!root || !cJSON_AddStringToObject(root.get(),"format","s3-workbench") ||
      !cJSON_AddNumberToObject(root.get(),"version",version) || !cJSON_AddStringToObject(root.get(),"board","HW678") ||
      !cJSON_AddStringToObject(root.get(),"name",name.c_str()) || !cJSON_AddNumberToObject(root.get(),"rgbPin",layout.rgbPin)) return false;
  auto* controls = cJSON_AddArrayToObject(root.get(),"controls");
  if (!controls) return false;
  for (int i = 0; i < layout.count; ++i) {
    const auto& c = layout.controls[i];
    const auto& rule = layout.rules[c.pin];
    Json row(cJSON_CreateObject(), cJSON_Delete);
    if (!row || (internal && !cJSON_AddNumberToObject(row.get(),"id",c.id)) ||
        !cJSON_AddStringToObject(row.get(),"name",c.name) || !cJSON_AddNumberToObject(row.get(),"pin",c.pin) ||
        !cJSON_AddStringToObject(row.get(),"mode",modes[c.mode]) || !cJSON_AddNumberToObject(row.get(),"hz",c.hz) ||
        !cJSON_AddNumberToObject(row.get(),"stop",c.stop) || !cJSON_AddNumberToObject(row.get(),"inverted",c.inverted) ||
        !cJSON_AddNumberToObject(row.get(),"pull",c.pull) || !cJSON_AddNumberToObject(row.get(),"percent",rule.percent) ||
        !addCondition(row.get(),"gate",rule.gate) || !addCondition(row.get(),"drive",rule.drive) ||
        !cJSON_AddItemToArray(controls,row.get())) return false;
    row.release();
  }
  if (!cJSON_AddStringToObject(root.get(),"ladder",ladder.c_str())) return false;
  if (m.mode != MotionOff) {
    auto* axis = cJSON_AddObjectToObject(root.get(),"motion");
    if (!axis || !cJSON_AddStringToObject(axis,"mode",m.mode == StepDir ? "stepDir" : "quadrature") ||
        !cJSON_AddNumberToObject(axis,"first",m.first) || !cJSON_AddNumberToObject(axis,"second",m.second) ||
        !cJSON_AddNumberToObject(axis,"rate",m.rate) || !cJSON_AddNumberToObject(axis,"steps",m.steps)) return false;
    if(version==3 && (!cJSON_AddNumberToObject(axis,"stepsPerMm",m.stepsPerMm) ||
       !cJSON_AddNumberToObject(axis,"accel",m.accel) || !cJSON_AddNumberToObject(axis,"decel",m.decel))) return false;
  }
  std::unique_ptr<char, decltype(&cJSON_free)> printed(cJSON_PrintUnformatted(root.get()), cJSON_free);
  if (!printed || strlen(printed.get()) > maxBytes) return false;
  file = printed.get();
  return file.length() == strlen(printed.get());
}

const char* decode(const char* file, size_t length, bool internal, Project& out, LogicPlan& logic, plc::Program& program) {
  if (!length || length > maxBytes || !boundedJson(file,length)) return "Invalid project file or file exceeds 16 KiB.";
  Json root(cJSON_ParseWithLengthOpts(file,length+1,nullptr,true), cJSON_Delete);
  if (!uniqueKeys(root.get())) return "Invalid project JSON or duplicate fields.";
  const char* format = stringField(root.get(),"format");
  const char* board = stringField(root.get(),"board");
  uint32_t version, rgb;
  if (!format || strcmp(format,"s3-workbench") || !integer(field(root.get(),"version"),3,version) || version < 1)
    return "Choose an S3 Workbench version 1, 2 or 3 project.";
  if (!board || strcmp(board,"HW678")) return "This project requires a different board.";
  const char* name = stringField(root.get(),"name");
  const char* ladder = stringField(root.get(),"ladder");
  if (!printable(name,maxName) || !ladder || strlen(ladder)>4096) return "Invalid project name or ladder program.";
  out.name=name; out.ladder=ladder;
  if (out.name.length()!=strlen(name) || out.ladder.length()!=strlen(ladder)) return "Insufficient memory for project.";
  auto& l = out.layout;
  l = {};
  if (!integer(field(root.get(),"rgbPin"),48,rgb) || (rgb!=38 && rgb!=48)) return "Invalid onboard RGB binding.";
  l.version=layoutVersion; l.rgbPin=rgb;
  const auto* axis = field(root.get(),"motion");
  if (version >= 2 || axis) {
    uint32_t first, second, rate, steps;
    if (version < 2 || !uniqueKeys(axis)) return "Invalid project motion configuration.";
    const char* mode = stringField(axis,"mode");
    if (!mode || (strcmp(mode,"stepDir") && strcmp(mode,"quadrature")) ||
        !integer(field(axis,"first"),48,first) || !integer(field(axis,"second"),48,second) ||
        !integer(field(axis,"steps"),maxMotionSteps,steps) || !integer(field(axis,"rate"),maxMotionRate,rate))
      return "Invalid motion mode, pins or move range.";
    l.motion = {strcmp(mode,"stepDir") == 0 ? StepDir : Quadrature, uint8_t(first), uint8_t(second), uint16_t(rate), steps};
    if(version==3) {
      const auto* scale=field(axis,"stepsPerMm");
      if(!cJSON_IsNumber(scale) || !integer(field(axis,"accel"),maxMotionRamp,l.motion.accel) ||
         !integer(field(axis,"decel"),maxMotionRamp,l.motion.decel)) return "Invalid axis calibration or ramp.";
      l.motion.stepsPerMm=scale->valuedouble;
    }
    if (!validMotion(l.motion,rgb)) return "Choose distinct free motion pins and a nonzero rate and count.";
  }
  const auto* rows = field(root.get(),"controls");
  if (!cJSON_IsArray(rows) || cJSON_GetArraySize(rows)>int(capacity)) return "Invalid control list.";
  uint32_t frequencies[4]{};
  int channels=0, timers=0;
  for (const cJSON* row=rows->child; row; row=row->next) {
    if (!uniqueKeys(row)) return "Invalid control record or duplicate fields.";
    const char* label=stringField(row,"name");
    const char* mode=stringField(row,"mode");
    uint32_t pin,hz,stop,inverted,pull,percent;
    if (!printable(label,40) || !mode || !integer(field(row,"pin"),48,pin) ||
        !integer(field(row,"hz"),maxPwmHz,hz) || !integer(field(row,"stop"),1,stop) ||
        !integer(field(row,"inverted"),1,inverted) || !integer(field(row,"pull"),2,pull) ||
        !integer(field(row,"percent"),100,percent)) return "A saved control has invalid settings.";
    auto& c=l.controls[l.count++];
    c.id=l.count;
    if (internal && !integer(field(row,"id"),UINT32_MAX,c.id)) return "Invalid stored control ID.";
    unsigned m=0; while(m<=Touch && strcmp(mode,modes[m])) ++m;
    c.mode=static_cast<Mode>(m); c.pin=pin; c.hz=hz; c.stop=stop; c.inverted=inverted; c.pull=pull;
    strcpy(c.name,label);
    if (!validControl(c,rgb)) return "A control uses an unavailable GPIO or mode.";
    if (isPwm(c.mode)) {
      int index=0; while(index<timers && frequencies[index]!=hz) ++index;
      if (++channels>8 || (index==timers && timers==4)) return "This project exceeds the PWM channels or timers.";
      if (index==timers) frequencies[timers++]=hz;
    }
    auto& rule=l.rules[pin];
    rule.percent=percent;
    if (!readCondition(field(row,"gate"),rule.gate) || !readCondition(field(row,"drive"),rule.drive))
      return "Invalid Boolean rule contacts.";
  }
  if (!validLayout(l)) return "Duplicate GPIO assignment or control ID.";
  if (const char* why=buildLogicPlan(l,logic)) return why;
  if (out.ladder.length()) return plc::parse(out.ladder,program);
  program={};
  return nullptr;
}
}
