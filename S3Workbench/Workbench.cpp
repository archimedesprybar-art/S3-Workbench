#include <Arduino.h>
#include <WiFi.h>
#include <DNSServer.h>
#include <WebServer.h>
#include <Preferences.h>
#include <driver/gpio.h>
#include <driver/ledc.h>
#include <esp_random.h>
#include "Board.h"
#include "Motion.h"
#include "Logic.h"
#include "WebPage.h"
#include "Wireless.h"
#include "Scope.h"
#include "Plc.h"
#include "Project.h"
#include <memory>
#include <new>

namespace {
WebServer server(80);
DNSServer portalDns;
const IPAddress apAddress(192,168,4,1);
const char portalHost[] = "192.168.4.1";
const char portalUrl[] = "http://192.168.4.1/";
Preferences prefs;
Layout layout{};
OutputState runtime[49];
LogicPlan runningPlan{}, draftPlan{};
plc::Program program{}, candidate{};
plc::Machine machine{};
String plcText;
String projectName = "Bench project";
uint32_t projectRevision = 1;
uint32_t plcRevision=1;
bool plcPins[49]{}, plcWriters[49]{};
bool plcOwnsMotion = false;
Mode plcModes[49]{};
uint32_t plcRunId=0;
constexpr char plcExample[] =
  "PLC1\nT Start 1 0 0\nT Reset 1 0 0\nT RunRequest 0 0 0\nT Ready 0 0 0\n"
  "T Drive 6 4 1000\nT Verified 0 0 0\nT VerifiedCycles 0 0 0\n"
  "T MeasuredHz 7 0 0\nT SignalValid 8 0 0\nT CaptureTimeMs 9 0 0\n"
  "R 1 3 1 0 0 0 2 0\nR 2 4 3 0 0 0 0 500\nR 0 5 4 0 0 0 0 50\n"
  "R 7 6 5 0 0 0 0 0\nR 5 7 6 0 0 0 0 0\nV 5 900 1100 1000";
constexpr char plcMotionExample[] =
  "PLC1\nT Forward 1 0 0\nT Reverse 1 0 0\nT Halt 1 0 0\n"
  "T ForwardEdge 0 0 0\nT ReverseEdge 0 0 0\nT HaltEdge 0 0 0\n"
  "T Busy 10 0 0\nT Done 11 0 0\nT Sent 12 0 0\nT CompletedMoves 0 0 0\n"
  "R 9 4 1 0 0 0 0 0\nR 10 5 2 0 0 0 0 0\nR 11 6 3 0 0 0 0 0\nR 5 10 8 0 0 0 0 0";
struct SensorValue { uint32_t value, time; bool valid; };
SensorValue sensors[49]{};
SemaphoreHandle_t lock;
MotionDrive axis;
bool storageReady = false, pressed = false;
uint32_t presses = 0, client = 0, color = 0;
String bootKey;
constexpr uint8_t firstRgbPin = 48;

// Only live GPIO state is shared with the watchdog. Keep flash writes, RGB
// transfers, sensor sampling, JSON formatting and socket I/O outside this lock.
struct Guard {
  Guard() { xSemaphoreTake(lock, portMAX_DELAY); }
  ~Guard() { xSemaphoreGive(lock); }
};


uint32_t newId() {
  uint32_t id;
  do { id = esp_random(); } while (id == 0);
  return id;
}

int findId(uint32_t id) {
  for (int i = 0; i < layout.count; ++i) if (layout.controls[i].id == id) return i;
  return -1;
}

bool persistProject(const Layout& pins, const String& name, const String& ladder) {
  String bytes;
  if (!storageReady || !benchfile::encode(pins,name,ladder,true,bytes)) return false;
  // A single NVS blob commits the layout and PLC program together across resets.
  if (prefs.putBytes("project1",bytes.c_str(),bytes.length()) != bytes.length()) return false;
  ++projectRevision;
  // Retire older keys only after the replacement was committed.
  if (prefs.isKey("layout")) prefs.remove("layout");
  if (prefs.isKey("plc1")) prefs.remove("plc1");
  return true;
}
bool save() {
  return persistProject(layout,projectName,plcText);
}

bool loadLayout() {
  const size_t size = prefs.getBytesLength("layout");
  if (size == sizeof(LayoutV3))
    return prefs.getBytes("layout", static_cast<LayoutV3*>(&layout), size) == size && benchfile::validLayout(layout);
  if (size == sizeof(SavedLayout<uint32_t>)) {
    auto& old = static_cast<SavedLayout<uint32_t>&>(layout);
    if (prefs.getBytes("layout", &old, size) != size || old.version != 2) return false;
    layout.version = layoutVersion;
    return benchfile::validLayout(layout);
  }
  SavedLayout<uint16_t> old{};
  if (size != sizeof(old) || prefs.getBytes("layout", &old, size) != size ||
      old.version != 1 || old.count > capacity) return false;
  layout.version = layoutVersion;
  layout.rgbPin = old.rgbPin;
  layout.count = old.count;
  for (int i = 0; i < old.count; ++i) {
    const auto& c = old.controls[i];
    if (c.hz > 20000) return false;
    auto& dest = layout.controls[i];
    dest = {c.id, {}, c.hz, c.pin, c.mode, c.stop, c.inverted, c.pull};
    memcpy(dest.name, c.name, sizeof(dest.name));
  }
  return benchfile::validLayout(layout);
}

bool configurePwm(const Control& c) {
  bool channels[8]{}, timers[4]{};
  auto& output = runtime[c.pin];
  int channel = output.channel, timer = -1;
  // Leave one bit of headroom below the S3's 14-bit counter limit so the
  // full-scale tick value is a valid steady 100% duty at every frequency.
  int bits = 2;
  while (bits < 13 && c.hz <= (pwmClockHz >> (bits + 1))) ++bits;
  for (uint8_t other : benchPins) {
    if (other == c.pin) continue;
    const auto& r = runtime[other];
    if (r.channel < 0) continue;
    channels[r.channel] = true;
    timers[r.timer] = true;
    if (r.requestedHz == c.hz) timer = r.timer;
  }
  if (channel < 0)
    for (int i = 0; i < 8; ++i) if (!channels[i]) { channel = i; break; }
  if (channel < 0) return false;
  if (timer < 0) {
    for (int i = 0; i < 4; ++i) if (!timers[i]) { timer = i; break; }
    if (timer < 0) return false;
    ledc_timer_config_t t{};
    t.speed_mode = LEDC_LOW_SPEED_MODE;
    t.duty_resolution = static_cast<ledc_timer_bit_t>(bits);
    t.timer_num = (ledc_timer_t)timer;
    t.freq_hz = c.hz;
    t.clk_cfg = LEDC_USE_APB_CLK;
    if (ledc_timer_config(&t) != ESP_OK) return false;
  }
  ledc_channel_config_t ch{};
  ch.gpio_num = c.pin;
  ch.speed_mode = LEDC_LOW_SPEED_MODE;
  ch.channel = (ledc_channel_t)channel;
  ch.timer_sel = (ledc_timer_t)timer;
  ch.flags.output_invert = c.inverted;
  if (ledc_channel_config(&ch) != ESP_OK) return false;
  output.channel = channel;
  output.timer = timer;
  output.dutySteps = 1u << bits;
  output.timerHz = ledc_get_freq(LEDC_LOW_SPEED_MODE, ch.timer_sel);
  output.requestedHz = c.hz;
  return true;
}

bool configure(const Control& c) {
  {
    Guard guard;
    runtime[c.pin] = OutputState{};
    runtime[c.pin].inverted = c.inverted;
    if (isPwm(c.mode)) return configurePwm(c);
    if (isOutput(c.mode)) {
      auto pin = (gpio_num_t)c.pin;
      gpio_set_level(pin, c.inverted);
      return gpio_set_direction(pin, GPIO_MODE_OUTPUT) == ESP_OK;
    }
  }
  pinMode(c.pin, c.mode == Input && c.pull == 1 ? INPUT_PULLUP :
                 c.mode == Input && c.pull == 2 ? INPUT_PULLDOWN : INPUT);
  return true;
}

// Caller holds the runtime lock. PWM channels are assigned before a control
// can accept commands, and an owner is set only on an active output.
bool writeOutput(uint8_t pin, int value) {
  auto& r = runtime[pin];
  if (r.channel >= 0) {
    auto ch = (ledc_channel_t)r.channel;
    // The runtime lock serializes both steps, including watchdog-initiated stops.
    if (ledc_set_duty(LEDC_LOW_SPEED_MODE, ch, value) != ESP_OK ||
        ledc_update_duty(LEDC_LOW_SPEED_MODE, ch) != ESP_OK) return false;
  } else if (gpio_set_level((gpio_num_t)pin, (value != 0) ^ r.inverted) != ESP_OK) return false;
  r.value = value;
  return true;
}

// Caller holds the runtime lock. Stop clears all sources of demand, including
// an armed rule waiting on a false condition.
bool stopOutput(uint8_t pin) {
  auto& r = runtime[pin];
  r.manual = 0;
  r.armed = false;
  r.owner = 0;
  return writeOutput(pin, 0);
}

void sampleLogicSensors() {
  static uint32_t last = 0;
  if (millis() - last < 20) return;
  last = millis();
  for (uint8_t pin : benchPins) {
    bool plcAnalog = plcPins[pin] && plcModes[pin]==Analog && pin!=program.probe;
    if (!runningPlan.source[pin] && !plcAnalog) continue;
    Mode m = plcAnalog ? Analog : runningPlan.modes[pin];
    if (m != Analog && m != Touch) continue;
    // The HTTP task also owns scope DMA, so the two ADC modes cannot overlap.
    uint32_t v = m == Analog ? analogReadMilliVolts(pin) : touchRead(pin);
    Guard guard;
    sensors[pin] = {v, millis(), true};
  }
}

// Caller holds the runtime lock. Each rule sees effective logical output
// states from earlier in the same pass, including active-low and PWM outputs.
void evaluateOutputs(uint32_t now) {
  if (!runningPlan.count) return;
  LogicSample samples[49]{};
  samples[0] = {pressed, true};
  for (uint8_t pin : benchPins) {
    if (!runningPlan.source[pin]) continue;
    Mode m = runningPlan.modes[pin];
    if (isOutput(m)) samples[pin] = {runtime[pin].value != 0, true};
    else if (m == Input) samples[pin] = {uint32_t(gpio_get_level((gpio_num_t)pin)), true};
    else samples[pin] = {sensors[pin].value, sensors[pin].valid && now - sensors[pin].time <= 250};
  }
  for (unsigned i = 0; i < runningPlan.count; ++i) {
    const auto& e = runningPlan.outputs[i];
    auto& r = runtime[e.pin];
    r.gateOpen = evaluate(e.rule.gate, samples, true);
    r.triggered = evaluate(e.rule.drive, samples, false);
    if (!r.gateOpen) {
      r.manual = 0;
      if (!r.armed) r.owner = 0;
    }
    int next = r.manual;
    if (!next && r.gateOpen && r.armed && r.triggered) {
      next = r.channel < 0 ? 1 : (e.rule.percent * r.dutySteps + 50) / 100;
    }
    if (next != r.value && !writeOutput(e.pin, next)) stopOutput(e.pin);
    samples[e.pin] = {r.value != 0, true};
  }
}

void installLogicPlan() {
  Guard guard;
  runningPlan = draftPlan;
  for (uint8_t p : benchPins) {
    runtime[p].gateOpen = true;
    runtime[p].triggered = false;
    if (!runningPlan.source[p]) sensors[p].valid = false;
  }
  evaluateOutputs(millis());
}

void releasePin(const Control& c) {
  {
    Guard guard;
    auto& r = runtime[c.pin];
    if (isOutput(c.mode)) writeOutput(c.pin, 0);
    if (r.channel >= 0) ledc_stop(LEDC_LOW_SPEED_MODE, (ledc_channel_t)r.channel, 0);
    r = OutputState{};
  }
  // Have the Arduino peripheral manager release any ADC/touch assignment.
  pinMode(c.pin, INPUT);
  gpio_reset_pin((gpio_num_t)c.pin);
  gpio_set_direction((gpio_num_t)c.pin, GPIO_MODE_INPUT);
}

void paint(uint32_t rgb) {
  rgbLedWrite(layout.rgbPin, (rgb >> 16) & 255, (rgb >> 8) & 255, rgb & 255);
  color = rgb;
}

// The scan task owns the input snapshot, ladder execution, and output commit.
// Capture and HTTP run in the main task and never block here on I/O.
void scanPlc(uint32_t now, uint32_t started, uint32_t period, uint32_t missed) {
  if (machine.state!=plc::Running) return;
  machine.periodUs=period; machine.maxPeriodUs=std::max(machine.maxPeriodUs,period);
  machine.missed+=missed;
  plc::sampleMotion(program,machine,axis.moving(),!strcmp(axis.status,"Complete"),axis.sent);
  for(int i=0;i<program.nt;++i) {
    const auto& t=program.tags[i];
    if(t.kind==plc::Boot) machine.values[i]=pressed;
    if(t.kind==plc::DigitalIn) machine.values[i]=gpio_get_level((gpio_num_t)t.pin);
    if(t.kind==plc::AnalogIn) {
      if(!sensors[t.pin].valid || now-sensors[t.pin].time>250) {
        machine.reason="Stale analog input"; machine.state=plc::Fault; break;
      }
      machine.values[i]=sensors[t.pin].value;
    }
  }
  if(machine.state==plc::Running) plc::step(program,machine,now);
  if(plcOwnsMotion && machine.state==plc::Running) {
    const auto request=machine.motionRequest;
    if(request==plc::HaltMove) {
      if(axis.moving()) axis.stop("Halted by rung");
    } else if(request==plc::ConflictingMoves) {
      machine.reason="Simultaneous Motion move requests"; machine.state=plc::Fault;
    } else if(request!=plc::NoMove) {
      const auto& profile=layout.motion;
      const uint32_t steps=machine.motionSteps ? machine.motionSteps : profile.steps;
      if(!axis.move(request==plc::ReverseMove,steps,profile.rate,0,true)) {
        machine.reason=axis.moving() ? "Motion axis already busy" : "Motion driver unavailable";
        machine.state=plc::Fault;
      } else {
        machine.motionStarted=true;
      }
    }
    if(!strcmp(axis.status,"Timer error")) {machine.reason="Motion timer failed"; machine.state=plc::Fault;}
  }
  for(int i=0;i<program.nt && machine.state==plc::Running;++i) {
    const auto& t=program.tags[i];
    if(!plc::output(t.kind)) continue;
    int target=t.kind==plc::PwmOut ? (machine.values[i]*runtime[t.pin].dutySteps+50)/100 : !!machine.values[i];
    if(target!=runtime[t.pin].value && !writeOutput(t.pin,target)) {
      machine.reason="GPIO driver rejected output"; machine.state=plc::Fault;
    }
  }
  if(machine.state==plc::Fault) {
    if(plcOwnsMotion && axis.moving()) axis.stop("PLC fault");
    plc::sampleMotion(program,machine,axis.moving(),!strcmp(axis.status,"Complete"),axis.sent);
    machine.pending=false;
    for(int i=0;i<program.nt;++i) if(plc::output(program.tags[i].kind)) {
      stopOutput(program.tags[i].pin); machine.values[i]=0;
    }
  }
  machine.execUs=micros()-started; machine.maxExecUs=std::max(machine.execUs,machine.maxExecUs);
}

void watchdog(void*) {
  bool lastRaw = false;
  uint32_t changed = millis();
  const TickType_t interval=pdMS_TO_TICKS(20);
  TickType_t scheduled=xTaskGetTickCount();
  uint32_t previous=micros();
  for (;;) {
    {
      Guard guard;
      uint32_t started=micros();
      uint32_t period=started-previous; previous=started;
      TickType_t skipped=(xTaskGetTickCount()-scheduled)/interval;
      scheduled+=skipped*interval;
      uint32_t now = millis();
      axis.checkLease(now);
      bool raw = digitalRead(0) == LOW;
      if (raw != lastRaw) { lastRaw = raw; changed = now; }
      if (raw != pressed && now - changed >= 30) { pressed = raw; if (raw) ++presses; }
      for (uint8_t pin : benchPins) {
        auto& r = runtime[pin];
        if (r.owner && now - r.lastSeen >= leaseMs) stopOutput(pin);
      }
      evaluateOutputs(now);
      scanPlc(now,started,period,skipped);
    }
    vTaskDelayUntil(&scheduled,interval);
  }
}

bool number(const String& s, uint32_t& out, uint32_t max = UINT32_MAX) {
  if (!s.length()) return false;
  uint64_t v = 0;
  for (size_t i = 0; i < s.length(); ++i) {
    char ch = s[i];
    if (ch < '0' || ch > '9') return false;
    v = v * 10 + (ch - '0');
    if (v > max) return false;
  }
  out = v;
  return true;
}

// Wire format: operator followed by (pin, negated, threshold) for each operand.
bool parseCondition(const String& data, Condition& c) {
  int start = 0;
  auto read = [&](uint32_t& value, uint32_t limit) {
    if (start > (int)data.length()) return false;
    int end = data.indexOf(',', start);
    if (end < 0) end = data.length();
    bool ok = number(data.substring(start, end), value, limit);
    start = end + 1;
    return ok;
  };
  uint32_t op;
  if (!read(op, Exclusive)) return false;
  c = {};
  c.op = static_cast<LogicOp>(op);
  const unsigned count = !op ? 0 : op == One ? 1 : 2;
  for (unsigned i = 0; i < count; ++i) {
    uint32_t pin, negate, above;
    if (!read(pin, 48) || !read(negate, 1) || !read(above, UINT32_MAX)) return false;
    c.terms[i] = {uint8_t(pin), uint8_t(negate), above};
  }
  return start == (int)data.length() + 1;
}

String conditionJson(const Condition& c) {
  String s = "[" + String(unsigned(c.op));
  unsigned count = !c.op ? 0 : c.op == One ? 1 : 2;
  for (unsigned i = 0; i < count; ++i) {
    const auto& t = c.terms[i];
    s += ',' + String(t.pin) + ',' + String(t.negate) + ',' + String(t.above);
  }
  return s + ']';
}

String quoted(const char* text) {
  String s = "\"";
  for (; *text; ++text) {
    if (*text == '\n') { s += "\\n"; continue; }
    if (*text == '"' || *text == '\\') s += '\\';
    if ((unsigned char)*text >= 32) s += *text;
  }
  return s + '"';
}

void reply(int status, const String& body) {
  server.sendHeader("Cache-Control", "no-store");
  server.send(status, "application/json", body);
}
void fail(int status, const char* why) { reply(status, String("{\"error\":") + quoted(why) + "}"); }

bool identify() {
  if (server.header("X-Workbench-Boot") != bootKey ||
      !number(server.header("X-Workbench-Client"), client) || !client) {
    fail(409, "Reconnect to synchronize with the board.");
    return false;
  }
  return true;
}

const Control* savedAt(uint8_t pin) {
  for(int i=0;i<layout.count;++i) if(layout.controls[i].pin==pin) return &layout.controls[i];
  return nullptr;
}
Mode bindingMode(plc::Kind k) {
  if(k==plc::AnalogIn) return Analog;
  if(k==plc::DigitalOut) return Switch;
  if(k==plc::PwmOut) return Pwm;
  return Input;
}
const char* checkBinding(uint8_t pin, Mode mode, bool probe) {
  if(layout.motion.uses(pin)) return "A PLC pin is reserved for Motion. Change its binding first.";
  if(pin==layout.rgbPin) return "A PLC pin is assigned to the RGB LED.";
  const Control* saved=savedAt(pin);
  if(!saved) return nullptr;
  bool compatible=saved->mode==mode || (mode==Pwm && isPwm(saved->mode)) || (probe && saved->mode==Input);
  if(!compatible) return "A PLC pin has an incompatible saved control. Check its GPIO binding.";
  if(probe && runningPlan.source[pin]) return "The capture pin is used by a saved logic rule.";
  if(isOutput(mode)) {
    if(layout.rules[pin].gate.op || layout.rules[pin].drive.op || runningPlan.source[pin])
      return "Choose an output outside the saved Boolean rules.";
    if(runtime[pin].value || runtime[pin].armed || runtime[pin].owner)
      return "Stop the saved output before giving it to the PLC.";
  }
  return nullptr;
}
bool takeBinding(uint8_t pin, Mode mode, uint32_t hz) {
  const Control* saved=savedAt(pin);
  plcPins[pin]=true; plcModes[pin]=mode; plcWriters[pin]=isOutput(mode);
  if(saved && saved->mode==mode && !isOutput(mode)) return true;
  if(saved) releasePin(*saved);
  Control binding{};
  binding.pin=pin; binding.mode=mode; binding.hz=hz;
  if(saved) binding.inverted=saved->inverted;
  return configure(binding);
}
bool stopPlc() {
  { Guard guard;
    if(plcOwnsMotion) {axis.stop("PLC stopped"); plcOwnsMotion=false;}
    machine.state=plc::Stopped; machine.pending=false; machine.pulses=0;
    ++machine.ticket;
    for(uint8_t pin:benchPins) if(plcWriters[pin]) stopOutput(pin);
    for(int i=0;i<program.nt;++i) {
      const auto kind=program.tags[i].kind;
      if(plc::output(kind) || kind==plc::MotionBusy || kind==plc::MotionDone) machine.values[i]=0;
      if(kind==plc::MotionSent) machine.values[i]=axis.sent;
    }
  }
  // Release every temporary timer before restoring any saved PWM frequency.
  for(uint8_t pin:benchPins) if(plcPins[pin]) {
    auto* saved=savedAt(pin);
    if(saved && saved->mode==plcModes[pin] && !isOutput(saved->mode) && pin!=program.probe) continue;
    Control binding{}; binding.pin=pin; binding.mode=plcModes[pin];
    releasePin(binding);
  }
  bool ok=true;
  for(uint8_t pin:benchPins) if(plcPins[pin]) {
    auto* saved=savedAt(pin);
    if(saved && (isOutput(saved->mode) || saved->mode!=plcModes[pin] || pin==program.probe)) ok=configure(*saved) && ok;
    plcPins[pin]=plcWriters[pin]=false;
  }
  { Guard guard;
    machine.reason=ok ? nullptr : "Could not restore a saved pin. Restart the board.";
    if(!ok) machine.state=plc::Fault;
  }
  return ok;
}
int runPlc(const char*& why) {
  { Guard guard;
    if(machine.state!=plc::Stopped) {why="Select STOP before RUN.";return 409;}
    if(!program.nr) {why="Save a valid PLC program first.";return 409;}
    if(program.ownsMotion && (layout.motion.mode==MotionOff || axis.moving())) {
      why="Save a Motion setup and stop any manual move before RUN.";return 409;
    }
    for(int i=0;i<program.nt;++i) {
      const auto& t=program.tags[i];
      if(plc::physical(t.kind)) {
        const char* error=checkBinding(t.pin,bindingMode(t.kind),false);
        if(error){why=error;return 409;}
      }
    }
    if(program.probe) { const char* error=checkBinding(program.probe,Analog,true);if(error){why=error;return 409;} }
  }
  for(int i=0;i<program.nt;++i) {
    const auto& t=program.tags[i];
    if(!plc::physical(t.kind)) continue;
    if(!takeBinding(t.pin,bindingMode(t.kind),t.hz)) {stopPlc();why="Could not allocate the PLC GPIO or PWM timer.";return 409;}
    if(t.kind==plc::AnalogIn) {
      uint32_t value=analogReadMilliVolts(t.pin);Guard g;sensors[t.pin]={value,millis(),true};
    }
  }
  if(program.probe && !takeBinding(program.probe,Analog,0)) {stopPlc();why="Could not reserve the capture input.";return 409;}
  { Guard guard;
    plcOwnsMotion=program.ownsMotion;
    if(plcOwnsMotion) {axis.stop("PLC ready");axis.sent=axis.requested=0;}
    machine={};machine.state=plc::Running;plcRunId=newId();
  }
  return 200;
}
void servicePlcCapture() {
  static uint32_t lastRun=0,lastTicket=0,lastTry=0;
  uint32_t run,ticket; uint8_t pin;
  { Guard g;
    if(machine.state!=plc::Running || !machine.pending) return;
    run=plcRunId;ticket=machine.ticket;pin=program.probe;
    if(run==lastRun && ticket==lastTicket && millis()-lastTry<120) return;
  }
  lastRun=run; lastTicket=ticket; lastTry=millis();
  const char* why=""; ScopeReading reading{};
  bool ok=captureScope(pin,0,50000,why,&reading)==200;
  Guard g;
  if(machine.state==plc::Running && machine.pending && machine.ticket==ticket && plcRunId==run) {
    machine.sampled=ok;machine.valid=ok && reading.valid;
    machine.measuredHz=machine.valid ? reading.hz : 0;
    machine.sampledAt=ok ? millis() : 0;
  }
}
int plcCommand(const String& op, const char*& why) {
  if(op=="plcStop") {
    if(!stopPlc()){why="Could not restore saved GPIO settings."; return 503;}
    return 200;
  }
  uint32_t rev;
  if(!number(server.arg("revision"),rev) || rev!=plcRevision){why="The saved PLC program changed. Reload its current version."; return 409;}
  if(op=="plcPulse") {
    uint32_t tag,run;
    Guard g;
    if(machine.state!=plc::Running || !number(server.arg("run"),run) || run!=plcRunId ||
       !number(server.arg("tag"),tag) || tag>=program.nt || program.tags[tag].kind!=plc::Button) {
      why="This button is unavailable for the current run."; return 409;
    }
    machine.pulses|=1UL<<tag; return 200;
  }
  if(!storageReady){why="Board storage is unavailable.";return 503;}
  if(op=="plcRun") return runPlc(why);
  if(op!="plcSave"){why="Unknown PLC command.";return 400;}
  { Guard g;if(machine.state!=plc::Stopped){why="Stop the PLC before editing its program.";return 409;} }
  String draft=server.arg("program");
  const char* error=plc::parse(draft,candidate);
  if(error){why=error;return 400;}
  if(!persistProject(layout,projectName,draft)){why="Could not persist PLC program.";return 503;}
  { Guard g;program=candidate;machine={}; }
  plcText=std::move(draft); ++plcRevision;
  return 200;
}
String plcStatus(uint32_t knownRevision) {
  plc::Machine s;
  { Guard guard;s=machine; }
  String json="{\"mode\":"+quoted(s.state==plc::Running?"RUN":s.state==plc::Fault?"FAULT":"STOP");
  json+=",\"fault\":"+quoted(s.reason?s.reason:"")+",\"revision\":"+String(plcRevision)+",\"run\":"+String(plcRunId);
  json+=",\"period\":"+String(s.periodUs)+",\"worst\":"+String(s.maxPeriodUs)+",\"exec\":"+String(s.execUs)+",\"maxExec\":"+String(s.maxExecUs)+",\"missed\":"+String(s.missed);
  json+=",\"values\":[";
  for(int i=0;i<program.nt;++i){
    if(i) json+=',';
    json+=program.tags[i].kind==plc::Hertz ? String(s.measuredHz,3) : String(s.values[i]);
  }
  json+="],\"power\":[";
  for(int i=0;i<program.nr;++i){if(i)json+=',';json+=String(s.blocks[i].power?1:0);}
  json+=']';
  if(knownRevision!=plcRevision) json+=",\"program\":"+quoted(plcText.c_str())+",\"example\":"+quoted(plcExample);
  return json+'}';
}

// Caller holds the GPIO lock. An armed rule can energize a currently idle pin.
bool projectIdle() {
  if (machine.state != plc::Stopped || axis.moving()) return false;
  for (int i=0; i<layout.count; ++i) {
    const auto& c = layout.controls[i];
    if (!isOutput(c.mode)) continue;
    const auto& r = runtime[c.pin];
    if (r.value || r.armed || r.owner) return false;
  }
  return true;
}

bool configureLayout(const Layout& pins) {
  for (int i=0; i<pins.count; ++i)
    if (!configure(pins.controls[i])) return false;
  return true;
}

int openProject(benchfile::Project& next, const char*& why) {
  {
    Guard guard;
    if (!projectIdle()) {
      why="Stop Motion and the PLC, and stop or disarm saved outputs before opening a project.";
      return 409;
    }
    runningPlan={};
    axis.bind({});
  }
  // Old IDs can still be in another browser's queue. Allocate IDs for this import.
  for (int i=0; i<next.layout.count; ++i) {
    uint32_t id;
    bool duplicate;
    do {
      id=newId(); duplicate=findId(id)>=0;
      for (int j=0; j<i; ++j) duplicate |= next.layout.controls[j].id==id;
    } while (duplicate);
    next.layout.controls[i].id=id;
  }
  paint(0);
  if (layout.rgbPin != next.layout.rgbPin) pinMode(layout.rgbPin,INPUT);
  for (int i=0; i<layout.count; ++i) releasePin(layout.controls[i]);
  bool configured = configureLayout(next.layout);
  if (!configured || !persistProject(next.layout,next.name,next.ladder)) {
    for (int i=0; i<next.layout.count; ++i) releasePin(next.layout.controls[i]);
    if (!configureLayout(layout)) {
      // Reboot into the previously committed project if the driver cannot recover.
      why="GPIO recovery requires a restart. Restoring the saved project.";
      Serial.println(why);
      ESP.restart();
      return 503;
    }
    buildLogicPlan(layout,draftPlan);
    { Guard g; axis.bind(layout.motion); }
    installLogicPlan();
    why=configured ? "Storage could not commit the project. The previous project is still open."
                   : "GPIO setup failed. The previous project is still open.";
    return 503;
  }
  {
    Guard guard;
    layout=next.layout;
    axis.bind(layout.motion);
    program=candidate;
    machine={};
    memset(sensors,0,sizeof(sensors));
  }
  plcText=std::move(next.ladder);
  projectName=std::move(next.name);
  ++plcRevision;
  plcRunId=0;
  bootKey=String(newId(),HEX);
  installLogicPlan();
  paint(0);
  return 200;
}

void projectRequest() {
  if (!identify()) return;
  const String action=server.arg("action");
  if (action=="example" || action=="motionExample") {
    std::unique_ptr<Layout> pins(new(std::nothrow) Layout{});
    if (!pins) {fail(503,"Insufficient memory to load example.");return;}
    pins->version=layoutVersion; pins->rgbPin=layout.rgbPin;
    const bool motion=action=="motionExample";
    if(motion) {
      pins->motion={StepDir,4,16,100,20};
    } else {
      pins->count=2;
      pins->controls[0]={1,"Wave output",1000,4,Pwm,1,0,0};
      pins->controls[1]={2,"Feedback input",1000,5,Input,0,0,0};
    }
    String file;
    if (!benchfile::encode(*pins,motion?"Stepper ladder":"GPIO loopback",motion?plcMotionExample:plcExample,false,file)) {fail(503,"Could not load example.");return;}
    reply(200,file);
    return;
  }
  if (action=="export") {
    String name=server.arg("name");
    name.trim();
    if (!benchfile::printable(name.c_str(),benchfile::maxName)) {fail(400,"Use a project name of 1 to 64 bytes.");return;}
    String file;
    if (!benchfile::encode(layout,name,plcText,false,file)) {fail(503,"Insufficient memory to export project.");return;}
    reply(200,file);
    return;
  }
  if (action!="preview" && action!="open") {fail(400,"Unknown project action.");return;}
  if (!storageReady) {fail(503,"Board storage is unavailable.");return;}
  uint32_t revision;
  if (action=="open" && (!number(server.arg("revision"),revision) || revision!=projectRevision)) {
    fail(409,"The saved bench changed. Preview this file again before replacing it.");return;
  }
  const String& file=server.arg("file");
  std::unique_ptr<benchfile::Project> next(new(std::nothrow) benchfile::Project);
  if (!next) {fail(503,"Insufficient memory to open project.");return;}
  const char* why=benchfile::decode(file.c_str(),file.length(),false,*next,draftPlan,candidate);
  if (why) {fail(400,why);return;}
  if (action=="preview") {
    reply(200,String("{\"revision\":")+projectRevision+",\"tags\":"+candidate.nt+
          ",\"rungs\":"+candidate.nr+",\"probe\":"+candidate.probe+"}");
    return;
  }
  int status=openProject(*next,why);
  if (status!=200) fail(status,why);
  else reply(200,"{\"ok\":true}");
}

bool loadProject() {
  size_t size=prefs.getBytesLength("project1");
  if (!size || size>benchfile::maxBytes) return false;
  std::unique_ptr<char[]> bytes(new(std::nothrow) char[size+1]);
  std::unique_ptr<benchfile::Project> saved(new(std::nothrow) benchfile::Project);
  if (!bytes || !saved || prefs.getBytes("project1",bytes.get(),size)!=size) return false;
  bytes[size]=0;
  if (benchfile::decode(bytes.get(),size,true,*saved,draftPlan,candidate)) return false;
  layout=saved->layout; projectName=std::move(saved->name);
  plcText=std::move(saved->ladder); program=candidate;
  return true;
}

String snapshot(bool live, uint32_t held) {
  String s;
  s.reserve(512 + 230 * layout.count);
  bool bootPressed;
  uint32_t bootPresses;
  { Guard guard; bootPressed = pressed; bootPresses = presses; }
  s = "{\"boot\":" + quoted(bootKey.c_str()) + ",\"rgbPin\":" + String(layout.rgbPin);
  bool idle;
  { Guard guard; idle=projectIdle(); }
  s += ",\"projectName\":" + quoted(projectName.c_str()) + ",\"projectRevision\":" + String(projectRevision);
  s += idle ? ",\"projectIdle\":true" : ",\"projectIdle\":false";
  s += ",\"color\":" + String(color) + ",\"pressed\":" + String(bootPressed ? "true" : "false");
  s += ",\"presses\":" + String(bootPresses) + ",\"uptime\":" + String(millis() / 1000);
  s += ",\"storage\":" + String(storageReady ? "true" : "false") + ",\"controls\":[";
  for (int i = 0; i < layout.count; ++i) {
    const auto& c = layout.controls[i];
    int value = 0;
    bool busy = false, armed = false, gateOpen = true, triggered = false, manual = false;
    if (isOutput(c.mode)) {
      Guard guard;
      auto& r = runtime[c.pin];
      if (live && r.owner == client && r.owner) {
        if (millis() - r.lastSeen >= leaseMs || (c.mode == Momentary && held != c.id)) stopOutput(c.pin);
        else r.lastSeen = millis();
      }
      value = r.value;
      busy = plcWriters[c.pin] || (r.owner && r.owner != client);
      armed = r.armed; gateOpen = r.gateOpen; triggered = r.triggered; manual = r.manual != 0;
    }
    if (i) s += ',';
    s += '{';
    const auto& rule = layout.rules[c.pin];
    if (rule.gate.op || rule.drive.op) {
      s += "\"gate\":" + conditionJson(rule.gate) + ",\"drive\":" + conditionJson(rule.drive);
      s += ",\"autoPct\":" + String(rule.percent) + ",\"armed\":" + String(armed);
      s += ",\"gateOpen\":" + String(gateOpen) + ",\"triggered\":" + String(triggered) + ",\"manual\":" + String(manual) + ',';
    }
    if (isPwm(c.mode)) {
      const auto& r = runtime[c.pin];
      // Timer configuration changes run only on this server task. 'value' is
      // the command sampled above under the watchdog lock.
      // Keep the integer percentage API for already-open clients.
      s += "\"ticks\":" + String(value) + ",\"steps\":" + String(r.dutySteps) + ",\"timerHz\":" + String(r.timerHz) + ',';
      value = r.dutySteps ? (value * 100 + r.dutySteps / 2) / r.dutySteps : 0;
    }
    const bool captureInput = plcPins[c.pin] && c.pin == program.probe;
    if (c.mode == Input && !captureInput) value = digitalRead(c.pin);
    if (plcPins[c.pin]) s += "\"plcOwned\":true,";
    if (c.mode == Analog && !captureInput) value = analogReadMilliVolts(c.pin);
    if (c.mode == Touch) value = touchRead(c.pin);
    s += "\"id\":" + String(c.id) + ",\"name\":" + quoted(c.name);
    s += ",\"pin\":" + String(c.pin) + ",\"mode\":" + quoted(modes[c.mode]);
    s += ",\"hz\":" + String(c.hz) + ",\"stop\":" + String(c.stop);
    s += ",\"inverted\":" + String(c.inverted) + ",\"pull\":" + String(c.pull);
    s += ",\"value\":" + (captureInput ? String("null") : String(value));
    s += ",\"busy\":" + String(busy ? "true" : "false") + '}';
  }
  s += "],\"plcPins\":[";
  bool firstPlcPin=true;
  for(uint8_t pin:benchPins) if(plcPins[pin]) {
    if(!firstPlcPin) s+=',';
    s+=String(pin);firstPlcPin=false;
  }
  s+=']';
  const auto& m = layout.motion;
  s += ",\"motion\":{\"mode\":" + quoted(m.mode == StepDir ? "stepDir" : m.mode == Quadrature ? "quadrature" : "off");
  s += ",\"first\":" + String(m.first) + ",\"second\":" + String(m.second);
  s += ",\"rate\":" + String(m.rate) + ",\"steps\":" + String(m.steps);
  s += ",\"stepsPerMm\":"+String(m.stepsPerMm,9)+",\"accel\":"+String(m.accel)+",\"decel\":"+String(m.decel);
  uint32_t motionRev, sent, requested;
  const char* motionStatus;
  bool moving, plcOwner;
  int32_t axisPosition; bool referenced;
  { Guard g;
    axis.checkLease(millis(), live ? client : 0);
    motionRev = axis.revision; sent = axis.sent; requested = axis.requested;
    moving = axis.moving(); plcOwner=plcOwnsMotion; motionStatus = axis.status;
    axisPosition=axis.position; referenced=axis.referenced;
  }
  s += ",\"revision\":" + String(motionRev) + ",\"sent\":" + String(sent) + ",\"requested\":" + String(requested);
  s += plcOwner ? ",\"plcOwned\":true" : ",\"plcOwned\":false";
  s += ",\"position\":"+String(axisPosition);
  s += referenced ? ",\"referenced\":true" : ",\"referenced\":false";
  s += ",\"moving\":" + String(moving ? "true" : "false") + ",\"status\":" + quoted(motionStatus) + "}";
  if(live && server.arg("panel")=="plc") {
    uint32_t revision=0;number(server.arg("revision"),revision);
    s+=",\"plc\":"+plcStatus(revision);
  }
  if (live && server.arg("panel") == "wireless" && server.arg("revision") != String(wirelessRevision())) {
    s += ",\"wireless\":";
    s += wirelessSnapshot();
  }
  if (live && server.arg("panel") == "scope" && scopeRevision() &&
      server.arg("revision") != String(scopeRevision())) {
    s += ",\"scope\":";
    s += scopeSummary();
  }
  return s + '}';
}

bool scopePinAvailable(uint32_t pin) {
  if (pin < 49 && layout.motion.uses(pin)) return false;
  if(pin<49 && plcPins[pin]) return false;
  if (pin < 1 || pin > 10 || !usablePin(pin) || pin == layout.rgbPin) return false;
  for (int i = 0; i < layout.count; ++i)
    if (layout.controls[i].pin == pin) return layout.controls[i].mode == Analog;
  return true;
}

int recordScope(uint32_t pin, uint32_t ref, uint32_t rate, const char*& why) {
  if (!scopePinAvailable(pin) || (ref && (!scopePinAvailable(ref) || ref == pin))) {
    why = "Choose distinct available ADC1 pins or saved analog inputs."; return 409;
  }
  return captureScope(pin, ref, rate, why);
}

// Explicit bench test. Temporary PWM uses the same allocator as saved outputs.
int loopbackScope(uint16_t hz, const char*& why) {
  if(layout.motion.uses(4)) {why="GPIO4 is reserved for Motion.";return 409;}
  if(plcPins[4]) {why="GPIO4 is reserved by the PLC.";return 409;}
  for (int i = 0; i < layout.count; ++i)
    if (layout.controls[i].pin == 4) { why = "GPIO4 has a saved control."; return 409; }
  if (!scopePinAvailable(5)) { why = "GPIO5 is unavailable for capture."; return 409; }
  Control pulse{};
  pulse.pin = 4; pulse.mode = Pwm; pulse.hz = hz;
  if (!configure(pulse)) { why = "No PWM channel or timer available."; return 409; }
  bool started;
  { Guard guard; started = writeOutput(4, runtime[4].dutySteps / 2); }
  int status = 503;
  if (started) {
    delay(2);
    status = recordScope(5, 0, 50000, why);
  } else why = "Could not start test PWM.";
  releasePin(pulse);
  return status;
}

void pollScopeSerial() {
  static char line[48];
  static size_t length = 0;
  while (Serial.available()) {
    const char ch = Serial.read();
    if (ch == '\r') continue;
    if (ch != '\n') { if (length < sizeof(line)) line[length++] = ch; continue; }
    if (length == sizeof(line)) { length = 0; continue; }
    line[length] = 0;
    length = 0;
    const char* why = "";
    int status;
    if (!strncmp(line,"PLC ",4)) {
      if(!strcmp(line,"PLC STATUS")) {Serial.printf("PLC %s\n",plcStatus(plcRevision).c_str()); continue;}
      if(!strcmp(line,"PLC STOP")) status=stopPlc()?200:503;
      else if(!strcmp(line,"PLC RUN")) status=storageReady?runPlc(why):503;
      else if(!strncmp(line,"PLC PULSE ",10)) {
        Guard g;status=409;why="Button unavailable.";
        for(int i=0;machine.state==plc::Running && i<program.nt;++i)
          if(program.tags[i].kind==plc::Button && !strcmp(line+10,program.tags[i].name)) {machine.pulses|=1UL<<i;status=200;break;}
      } else continue;
      Serial.printf("PLC %d %s\n",status,status==200?"OK":why);continue;
    }
    if (!strcmp(line, "SCOPE INPUT") || !strcmp(line, "SCOPE INPUT 50000")) status = recordScope(5, 0, 50000, why);
    else if (!strcmp(line, "SCOPE INPUT 83333")) status = recordScope(5, 0, 83333, why);
    else if (!strcmp(line, "SCOPE INPUT 10000")) status = recordScope(5, 0, 10000, why);
    else if (!strcmp(line, "SCOPE LOOPBACK 1000")) status = loopbackScope(1000, why);
    else if (!strcmp(line, "SCOPE LOOPBACK 2000")) status = loopbackScope(2000, why);
    else continue;
    Serial.printf("SCOPE %d %s\n", status, status == 200 ? scopeSummary().c_str() : why);
  }
}

bool motionDecimal(const String& value,double& result) {
  if(!value.length() || value.length()>32) return false;
  char* end;
  result=strtod(value.c_str(),&end);
  return end!=value.c_str() && !*end && std::isfinite(result);
}

int motionCommand(const String& op, const char*& why) {
  if (op == "motionStop") {
    if(plcOwnsMotion) return plcCommand("plcStop",why);
    Guard g; axis.stop("Stopped"); return 200;
  }
  uint32_t revision;
  if (!number(server.arg("revision"),revision)) { why="Missing Motion revision."; return 400; }
  {
    Guard g;
    axis.checkLease(millis());
    if (plcOwnsMotion) { why="Motion is assigned to the PLC. Select PLC STOP first."; return 409; }
    if (revision != axis.revision || axis.moving()) { why="Motion changed or a move is running. Refresh first."; return 409; }
  }
  if(op=="motionZero" || op=="motionAbsolute" || op=="motionRelative") {
    if(layout.motion.mode==MotionOff) {why="Save a Motion setup first.";return 409;}
    if(op=="motionZero") {Guard g;axis.zero();return 200;}
    double mm;
    if(!motionDecimal(server.arg("mm"),mm)) {why="Enter a finite distance in millimeters.";return 400;}
    Guard g;
    const char* error=axis.moveMm(mm,op=="motionAbsolute",client);
    if(error) {why=error;return 409;}
    return 200;
  }
  if (op == "motionMove") {
    uint32_t steps, rate, reverse;
    if (!number(server.arg("steps"),steps,maxMotionSteps) || !steps ||
        !number(server.arg("rate"),rate,maxMotionRate) || !rate || !number(server.arg("reverse"),reverse,1)) {
      why="Choose 1–100000 increments and 1–1000 increments per second."; return 400;
    }
    if (layout.motion.mode == MotionOff) { why="Save a Motion pin assignment first."; return 409; }
    Guard g;
    if (!axis.move(reverse,steps,rate,client)) { why="Motion timer unavailable."; return 503; }
    return 200;
  }
  if (op != "motionSave") { why="Unknown Motion command."; return 400; }
  if (!storageReady) { why="Board storage is unavailable."; return 503; }
  MotionBinding next{};
  const String mode = server.arg("mode");
  if (mode != "off") {
    if (mode != "stepDir" && mode != "quadrature") { why="Unknown Motion interface."; return 400; }
    uint32_t first, second, steps, rate;
    if (!number(server.arg("first"),first,48) || !number(server.arg("second"),second,48) ||
        !number(server.arg("steps"),steps,maxMotionSteps) || !number(server.arg("rate"),rate,maxMotionRate)) {
      why="Invalid motion pins, count or rate."; return 400;
    }
    next = {mode == "stepDir" ? StepDir : Quadrature, uint8_t(first), uint8_t(second), uint16_t(rate), steps};
    if(server.hasArg("stepsPerMm") || server.hasArg("accel") || server.hasArg("decel")) {
      if(!motionDecimal(server.arg("stepsPerMm"),next.stepsPerMm) ||
         !number(server.arg("accel"),next.accel,maxMotionRamp) || !number(server.arg("decel"),next.decel,maxMotionRamp)) {
        why="Check steps/mm and both ramp settings.";return 400;
      }
    } else if(layout.motion.mode!=MotionOff) {
      next.stepsPerMm=layout.motion.stepsPerMm;next.accel=layout.motion.accel;next.decel=layout.motion.decel;
    }
    if (!validMotion(next,layout.rgbPin) || savedAt(first) || savedAt(second) || plcPins[first] || plcPins[second]) {
      why="Choose distinct free output pins, a positive count and a positive rate."; return 409;
    }
  }
  auto previous = layout.motion;
  layout.motion = next;
  if (!save()) { layout.motion = previous; why="Could not save Motion setup."; return 503; }
  { Guard g; axis.bind(next); }
  return 200;
}

int mutate(const String& op, const char*& why) {
  if(op.startsWith("motion")) return motionCommand(op,why);
  if(op.startsWith("plc")) return plcCommand(op,why);
  // The HTTP task serializes changes to the saved layout.
  if (op == "scan") return startWirelessScan(server.arg("kind"), why);
  if (op == "capture") {
    uint32_t pin, ref, rate;
    if (!number(server.arg("pin"), pin, 10) || !number(server.arg("ref"), ref, 10) ||
        !number(server.arg("rate"), rate, 83333)) { why = "Invalid ADC capture settings."; return 400; }
    return recordScope(pin, ref, rate, why);
  }
  if (op == "loopback") return loopbackScope(1000, why);
  uint32_t id = 0, value = 0;
  number(server.arg("id"), id);
  int idx = findId(id);
  if(idx>=0 && plcPins[layout.controls[idx].pin] && (op=="arm" || op=="set")) {
    if(op=="set" && plcWriters[layout.controls[idx].pin] &&
       (server.hasArg("ticks") ? server.arg("ticks") : server.arg("value"))=="0") return plcCommand("plcStop",why);
    why="PLC owns this pin. Select PLC STOP for manual control."; return 409;
  }
  if(op=="add" || op=="remove" || op=="settings" || op=="rgbPin" || op=="logic") {
    Guard g;if(machine.state!=plc::Stopped){why="Stop the PLC before changing saved I/O configuration.";return 409;}
  }
  if (op == "set") {
    if (idx < 0) { why = "This control has been removed."; return 404; }
    const auto& c = layout.controls[idx];
    const bool exact = server.hasArg("ticks");
    const auto& output = runtime[c.pin];
    if (exact) {
      uint32_t hz;
      if (!isPwm(c.mode) || !number(server.arg("ticks"), value, output.dutySteps)) {
        why = "Invalid PWM duty step."; return 400;
      }
      if (!number(server.arg("hz"), hz) || hz != c.hz) {
        why = "PWM frequency changed. Refresh the control."; return 409;
      }
    } else if (!isOutput(c.mode) || !number(server.arg("value"), value, isPwm(c.mode) ? 100 : 1)) {
      why = "Invalid output value."; return 400;
    } else if (isPwm(c.mode)) value = (value * output.dutySteps + 50) / 100;
    Guard guard;
    auto& r = runtime[c.pin];
    if (!value) {
      if (!stopOutput(c.pin)) { why = "The output driver rejected Stop."; return 503; }
      return 200;
    }
    evaluateOutputs(millis());
    if (r.owner && r.owner != client) { why = "Another browser is operating this control."; return 409; }
    if (!r.gateOpen) { why = "The enable condition is false."; return 409; }
    if (!writeOutput(c.pin, value)) { why = "The output driver rejected the command."; return 503; }
    r.manual = value;
    if (value && c.stop) { r.owner = client; r.lastSeen = millis(); }
    return 200;
  }
  if (op == "color") {
    if (!number(server.arg("value"), value, 0xffffff)) { why = "Invalid color."; return 400; }
    paint(value);
    return 200;
  }
  if (!storageReady) { why = "Board storage is unavailable."; return 503; }
  if (op == "rgbPin") {
    if (!number(server.arg("pin"), value) || (value != 38 && value != 48)) { why = "Choose GPIO38 or GPIO48."; return 400; }
    if (value == layout.rgbPin) return 200;
    if (layout.motion.uses(value)) { why="That pin is assigned to Motion."; return 409; }
    for (int i = 0; i < layout.count; ++i) if (layout.controls[i].pin == value) { why = "That pin has a saved control."; return 409; }
    uint8_t prev = layout.rgbPin;
    layout.rgbPin = value;
    if (!save()) { layout.rgbPin = prev; why = "Could not save the LED pin."; return 503; }
    layout.rgbPin = prev;
    paint(0);
    pinMode(prev, INPUT);
    layout.rgbPin = value;
    paint(0);
    return 200;
  }
  if (op == "add") {
    Control c{};
    do { c.id = newId(); } while (findId(c.id) != -1);
    String name = server.arg("name");
    name.trim();
    if (name.isEmpty() || name.length() >= sizeof(c.name)) { why = "Use a name of 1 to 40 bytes."; return 400; }
    for (char ch : name) if ((uint8_t)ch < 32) { why = "Control names must be printable."; return 400; }
    name.toCharArray(c.name, sizeof(c.name));
    int mode = 0;
    while (mode <= Touch && server.arg("mode") != modes[mode]) ++mode;
    c.mode = (Mode)mode;
    uint32_t pin, hz, stop, inverted, pull;
    if (!number(server.arg("pin"), pin, 48) || !number(server.arg("hz"), hz, maxPwmHz) ||
        !number(server.arg("stop"), stop, 1) || !number(server.arg("inverted"), inverted, 1) ||
        !number(server.arg("pull"), pull, 2)) { why = "Invalid control configuration."; return 400; }
    c.pin = pin; c.hz = hz; c.stop = stop; c.inverted = inverted; c.pull = pull;
    if (layout.motion.uses(c.pin)) { why="That pin is assigned to Motion."; return 409; }
    if (!benchfile::validControl(c, layout.rgbPin)) { why = "This pin or configuration is unavailable."; return 400; }
    for (int i = 0; i < layout.count; ++i) if (layout.controls[i].pin == c.pin) { why = "That pin already has a control."; return 409; }
    if (layout.count >= capacity || !configure(c)) { why = "No available peripheral channel or timer for this configuration."; return 409; }
    layout.controls[layout.count++] = c;
    if (!save()) { --layout.count; releasePin(c); why = "Could not save the control."; return 503; }
    return 200;
  }
  if (idx < 0) { why = "This control has been removed."; return 404; }
  auto& current = layout.controls[idx];
  if (op == "logic") {
    if (!isOutput(current.mode)) { why = "Choose an output for the rule."; return 400; }
    OutputRule next{};
    uint32_t pct;
    if (!parseCondition(server.arg("gate"), next.gate) || !parseCondition(server.arg("drive"), next.drive) ||
        !number(server.arg("percent"), pct, 100) || !pct) { why = "Invalid condition or automatic duty."; return 400; }
    next.percent = pct;
    { Guard guard; auto& r = runtime[current.pin];
      if (r.value || r.armed) { why = "Stop this output before editing its logic."; return 409; } }
    auto& rule = layout.rules[current.pin];
    const auto previous = rule;
    rule = next;
    const char* error = buildLogicPlan(layout, draftPlan);
    if (error) { rule = previous; why = error; return 400; }
    if (!save()) { rule = previous; why = "Could not save the rule."; return 503; }
    installLogicPlan();
    return 200;
  }
  if (op == "arm") {
    if (!layout.rules[current.pin].drive.op) { why = "Configure an automatic condition first."; return 400; }
    Guard guard;
    auto& r = runtime[current.pin];
    if (r.owner && r.owner != client) { why = "Another browser is operating this control."; return 409; }
    r.manual = 0;
    r.armed = true;
    if (current.stop) { r.owner = client; r.lastSeen = millis(); }
    evaluateOutputs(millis());
    return 200;
  }
  if (op == "settings") {
    String name = server.arg("name");
    name.trim();
    if (name.isEmpty() || name.length() >= sizeof(current.name) ||
        !number(server.arg("stop"), value, 1) || (current.mode == Momentary && !value)) {
      why = "Invalid name or connection-loss setting."; return 400;
    }
    for (char ch : name) if ((uint8_t)ch < 32) { why = "Control names must be printable."; return 400; }
    Control old = current;
    uint32_t hz = old.hz;
    if (server.hasArg("hz") && (!isPwm(old.mode) || !number(server.arg("hz"), hz, maxPwmHz) || hz < 50)) {
      why = "PWM frequency must be 50 Hz to 20 MHz."; return 400;
    }
    if (old.stop != value || hz != old.hz) {
      Guard guard;
      if (runtime[current.pin].value || runtime[current.pin].armed) { why = "Stop the output before changing its frequency or disconnect setting."; return 409; }
      if (hz != old.hz) {
        Control next = old;
        next.hz = hz;
        if (!configurePwm(next)) {
          if (!configurePwm(old)) { why = "PWM restore failed. Restart the board."; return 503; }
          why = "Could not assign a PWM timer at that frequency."; return 409;
        }
      }
    }
    name.toCharArray(current.name, sizeof(current.name));
    current.stop = value;
    current.hz = hz;
    if (!save()) {
      current = old;
      if (hz != old.hz) {
        Guard guard;
        if (!configurePwm(old)) { why = "PWM restore failed. Restart the board."; return 503; }
      }
      why = "Could not save settings."; return 503;
    }
    return 200;
  }
  if (op == "move") {
    String dir = server.arg("dir");
    if (dir != "up" && dir != "down") { why = "Invalid direction."; return 400; }
    int dest = idx + (dir == "up" ? -1 : 1);
    if (dest < 0 || dest >= layout.count) return 200;
    std::swap(current, layout.controls[dest]);
    if (!save()) { std::swap(current, layout.controls[dest]); why = "Could not save the order."; return 503; }
    return 200;
  }
  if (op == "remove") {
    Control old = current;
    if (runningPlan.source[old.pin]) { why = "Remove this source from its dependent rules first."; return 409; }
    const auto previousRule = layout.rules[old.pin];
    layout.rules[old.pin] = {};
    for (int i = idx; i + 1 < layout.count; ++i) layout.controls[i] = layout.controls[i + 1];
    --layout.count;
    if (!save()) {
      for (int i = layout.count; i > idx; --i) layout.controls[i] = layout.controls[i - 1];
      ++layout.count; layout.controls[idx] = old;
      layout.rules[old.pin] = previousRule;
      why = "Could not remove the control."; return 503;
    }
    buildLogicPlan(layout, draftPlan);
    installLogicPlan();
    releasePin(old);
    return 200;
  }
  why = "Unknown command."; return 400;
}
bool routePortal(WebServer& request, Middleware::Callback next) {
  const String host=request.hostHeader();
  const bool local=host.isEmpty() || host==portalHost || host=="192.168.4.1:80";
  const bool navigation=request.method()==HTTP_GET || request.method()==HTTP_HEAD;
  if (local) {
    if (!navigation) return next();
    const String path=request.uri();
    if (path!="/generate_204" && path!="/gen_204" && path!="/hotspot-detect.html" &&
        path!="/library/test/success.html" && path!="/connecttest.txt" &&
        path!="/ncsi.txt" && path!="/redirect") return next();
  }
  // Send the dashboard and its control API only from the board's own origin.
  request.sendHeader("Cache-Control","no-store");
  if (navigation) {
    request.sendHeader("Location",portalUrl);
    request.send(302,"text/plain","");
  } else {
    request.send(421,"text/plain","Use the workbench address.");
  }
  return true;
}
}  // namespace

void startWorkbench() {
  Serial.begin(115200);
  lock = xSemaphoreCreateMutex();
  if (!lock) abort();
  pinMode(0, INPUT_PULLUP);
  layout.version = layoutVersion; layout.rgbPin = firstRgbPin;
  storageReady = prefs.begin("workbench", false);
  if (storageReady && prefs.isKey("project1")) {
    if (!loadProject()) {
      draftPlan={};
      storageReady=false;
    }
  } else {
    plcText=storageReady ? prefs.getString("plc1",plcExample) : String(plcExample);
    if(plc::parse(plcText,program)) {program={};plcText="";}
    if (storageReady && prefs.isKey("layout") && (!loadLayout() || buildLogicPlan(layout,draftPlan))) {
      layout = {};
      layout.version = layoutVersion; layout.rgbPin = firstRgbPin;
      storageReady = false;  // Preserve unreadable data for recovery.
      draftPlan = {};
    }
  }
  for (int i = 0; i < layout.count; ++i) {
    if (!configure(layout.controls[i])) { Serial.println("Saved control could not start."); abort(); }
  }
  installLogicPlan();
  if (!axis.begin()) Serial.println("Motion timer unavailable.");
  axis.bind(layout.motion);
  paint(0);
  if (xTaskCreate(watchdog, "output-watch", 4096, nullptr, 3, nullptr) != pdPASS) abort();
  bootKey = String(newId(), HEX);
  // Retain a per-board password across restarts. Read it over the COM port.
  String pass = storageReady ? prefs.getString("ap-pass", "") : "";
  if (pass.length() < 8) {
    char generated[17];
    snprintf(generated, sizeof(generated), "%08lx%08lx", (unsigned long)newId(), (unsigned long)newId());
    pass = generated;
    if (storageReady) prefs.putString("ap-pass", pass);
  }
  WiFi.mode(WIFI_AP);
  if (!WiFi.softAPConfig(apAddress, apAddress, IPAddress(255,255,255,0), IPAddress(192,168,4,2), apAddress) ||
      !WiFi.softAP("S3-Workbench", pass.c_str())) {
    Serial.println("Could not start access point."); return;
  }
  Serial.printf("\nS3-Workbench  |  Wi-Fi password: %s  |  http://192.168.4.1\n", pass.c_str());
  const char* headers[] = {"X-Workbench-Boot", "X-Workbench-Client"};
  server.collectHeaders(headers, 2);
  server.addMiddleware(routePortal);
  server.on("/", HTTP_GET, [] {
    server.sendHeader("Content-Encoding", "gzip");
    server.sendHeader("Cache-Control", "no-cache");
    server.send_P(200, "text/html; charset=utf-8", (const char*)webPage, sizeof(webPage));
  });
  server.on("/api/state", HTTP_GET, [] { client = 0; reply(200, snapshot(false, 0)); });
  server.on("/api/project", HTTP_POST, projectRequest);
  server.on("/api/scope/capture.csv", HTTP_GET, [] {
    if (server.arg("boot") != bootKey) { fail(404, "Capture unavailable."); return; }
    serveScopeCsv(server);
  });
  server.on("/api/live", HTTP_POST, [] {
    if (!identify()) return;
    uint32_t held = 0;
    number(server.arg("held"), held);
    reply(200, snapshot(true, held));
  });
  server.on("/api/control", HTTP_POST, [] {
    if (!identify()) return;
    const char* why = "";
    int status = mutate(server.arg("op"), why);
    if (status != 200) fail(status, why);
    else reply(200, "{\"ok\":true}");
  });
  server.onNotFound([] { fail(404, "Unknown route."); });
  server.begin();
  portalDns.setTTL(0);
  if (!portalDns.start(53,"*",apAddress)) Serial.println("Portal DNS unavailable. Use the workbench IP address.");
}

void serveWorkbench() {
  sampleLogicSensors();
  servicePlcCapture();
  pollWirelessScan();
  pollScopeSerial();
  server.handleClient();
  delay(1);
}
