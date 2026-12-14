#include "Motion.h"
#include <driver/gpio.h>
#include <cmath>

bool MotionDrive::begin() {
  gptimer_config_t cfg{};
  cfg.clk_src=GPTIMER_CLK_SRC_DEFAULT;
  cfg.direction=GPTIMER_COUNT_UP;
  cfg.resolution_hz=1000000;
  if(gptimer_new_timer(&cfg,&timer)!=ESP_OK) return false;
  gptimer_event_callbacks_t callbacks{};
  callbacks.on_alarm=alarm;
  if(gptimer_register_event_callbacks(timer,&callbacks,this)==ESP_OK && gptimer_enable(timer)==ESP_OK) {
    if(gptimer_start(timer)==ESP_OK) return true;
    gptimer_disable(timer);
  }
  gptimer_del_timer(timer); timer=nullptr;
  return false;
}

void MotionDrive::bind(const MotionBinding& next) {
  const bool remap=next.mode!=binding.mode || next.first!=binding.first || next.second!=binding.second;
  if(remap && binding.mode!=MotionOff) {
    pinMode(binding.first,INPUT); pinMode(binding.second,INPUT);
  }
  if(remap || next.stepsPerMm!=binding.stepsPerMm) { position=0; referenced=false; }
  binding=next;
  if(remap && next.mode!=MotionOff) {
    for(uint8_t pin:{next.first,next.second}) {
      gpio_set_level((gpio_num_t)pin,0); pinMode(pin,OUTPUT); gpio_set_level((gpio_num_t)pin,0);
    }
  }
  if(remap) phase=0;
  sent=requested=0; status="Idle"; ++revision;
}

// Integer square root avoids floating-point operations in interrupt context.
static uint32_t axisSqrt(uint32_t n) {
  uint32_t result=0;
  for(uint32_t bit=1UL<<28;bit;bit>>=2) {
    if(n>=result+bit) { n-=result+bit; result=(result>>1)+bit; }
    else result>>=1;
  }
  return result;
}

uint32_t MotionDrive::speed16(uint32_t halfStep) const {
  uint32_t squared=limitRate*limitRate;
  if(binding.accel) squared=std::min<uint64_t>(squared,uint64_t(binding.accel)*halfStep);
  if(binding.decel) squared=std::min<uint64_t>(squared,uint64_t(binding.decel)*(2*requested-halfStep));
  return axisSqrt(squared*256);
}

uint32_t MotionDrive::interval(uint32_t index) const {
  if(!binding.accel && !binding.decel) return (1000000+limitRate/2)/limitRate;
  // Integrate two half-steps using their boundary velocities. This covers
  // single-step and short triangular moves without a zero/zero endpoint.
  const uint32_t left=speed16(2*index), mid=speed16(2*index+1), right=speed16(2*index+2);
  return (16000000+(left+mid)/2)/(left+mid) + (16000000+(mid+right)/2)/(mid+right);
}

bool MotionDrive::arm(uint64_t time) {
  deadline=time;
  gptimer_alarm_config_t config{};
  config.alarm_count=time;
  if(gptimer_set_alarm_action(timer,&config)==ESP_OK) return true;
  if(high) gpio_set_level((gpio_num_t)binding.first,0);
  running=high=false; timerError=true;
  return false;
}

bool MotionDrive::alarm(gptimer_handle_t, const gptimer_alarm_event_data_t* evt, void* ctx) {
  auto& m=*static_cast<MotionDrive*>(ctx);
  portENTER_CRITICAL_ISR(&m.pulseLock);
  if(m.running && evt->alarm_value==m.deadline) {
    if(m.high) {
      gpio_set_level((gpio_num_t)m.binding.first,0); m.high=false;
    } else {
      if(m.binding.mode==StepDir) {
        gpio_set_level((gpio_num_t)m.binding.first,1); m.high=true;
      } else {
        const uint8_t old=m.phase^(m.phase>>1);
        m.phase=(m.phase+(m.backwards?3:1))&3;
        const uint8_t ab=m.phase^(m.phase>>1);
        if((old^ab)&2) gpio_set_level((gpio_num_t)m.binding.first,ab>>1);
        else gpio_set_level((gpio_num_t)m.binding.second,ab&1);
      }
      ++m.emitted;
      gptimer_get_raw_count(m.timer,&m.riseTime);
    }
    if(m.high) m.arm(m.riseTime+32);
    else if(m.emitted==m.requested) m.running=false;
    else {
      const uint32_t period=m.interval(m.emitted);
      uint64_t now; gptimer_get_raw_count(m.timer,&now);
      const uint64_t next=m.riseTime+period;
      m.arm(next>now+32 ? next : now+period);
    }
  }
  portEXIT_CRITICAL_ISR(&m.pulseLock);
  return false;
}

bool MotionDrive::move(bool reverse,uint32_t steps,uint32_t rate,uint32_t client,bool fromPlc) {
  sync();
  const int64_t target=int64_t(position)+(reverse?-int64_t(steps):int64_t(steps));
  if(!timer || moving() || (!client && !fromPlc) || binding.mode==MotionOff || !steps || steps>maxMotionSteps ||
     !rate || rate>maxMotionRate || target<INT32_MIN || target>INT32_MAX) return false;
  backwards=reverse; requested=steps; sent=0; origin=position; limitRate=rate;
  owner=client; autonomous=fromPlc; lastSeen=millis();
  status=reverse?"Reverse":"Forward"; ++revision;
  if(binding.mode==StepDir) gpio_set_level((gpio_num_t)binding.second,reverse);
  portENTER_CRITICAL(&pulseLock);
  emitted=0; running=true; high=timerError=false;
  uint64_t now; gptimer_get_raw_count(timer,&now);
  const bool ok=arm(now+interval(0));
  portEXIT_CRITICAL(&pulseLock);
  if(!ok) sync();
  return ok;
}

void MotionDrive::sync() {
  if(!moving()) return;
  portENTER_CRITICAL(&pulseLock);
  sent=emitted;
  const bool done=!running, error=timerError;
  portEXIT_CRITICAL(&pulseLock);
  position=int32_t(int64_t(origin)+(backwards?-int64_t(sent):int64_t(sent)));
  if(done) {owner=0; autonomous=false; status=error?"Timer error":"Complete"; ++revision;}
}

void MotionDrive::stop(const char* reason) {
  portENTER_CRITICAL(&pulseLock);
  if(running) {
    running=false;
    gptimer_set_alarm_action(timer,nullptr);
    if(high) {delayMicroseconds(32); gpio_set_level((gpio_num_t)binding.first,0); high=false;}
  }
  portEXIT_CRITICAL(&pulseLock);
  sync(); owner=0; autonomous=false; status=reason; ++revision;
}

void MotionDrive::zero() { position=0; referenced=true; ++revision; }

const char* MotionDrive::moveMm(double mm,bool absolute,uint32_t client) {
  if(absolute && !referenced) return "Set the current position to zero before an absolute move.";
  const double scaled=mm*binding.stepsPerMm;
  if(!std::isfinite(scaled) || scaled<INT32_MIN || scaled>INT32_MAX) return "Position exceeds the axis coordinate range.";
  const int64_t quantized=std::llround(scaled);
  const int64_t delta=absolute ? quantized-position : quantized;
  const int64_t target=int64_t(position)+delta;
  if(delta>maxMotionSteps || delta< -int64_t(maxMotionSteps) || target<INT32_MIN || target>INT32_MAX)
    return "Move exceeds the axis travel per command or coordinate range.";
  if(!delta) {sent=requested=0; status="Complete"; ++revision; return nullptr;}
  return move(delta<0,uint32_t(delta<0?-delta:delta),binding.rate,client) ? nullptr : "Motion timer unavailable.";
}

void MotionDrive::checkLease(uint32_t now,uint32_t renewingClient) {
  sync();
  if(!owner) return;
  if(now-lastSeen>=leaseMs) stop("Connection timeout");
  else if(renewingClient==owner) lastSeen=now;
}
