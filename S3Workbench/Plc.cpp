#include "Plc.h"
#include <limits.h>
#include <ctype.h>

namespace plc {
namespace {
bool integer(const char* s, long lo, long hi, long& v) {
  if (!s || !*s) return false;
  char* end;
  errno = 0;
  v = strtol(s, &end, 10);
  return !errno && !*end && v >= lo && v <= hi;
}
bool ident(const char* s) {
  if (!*s || strlen(s)>24 || !(isalpha((unsigned char)*s) || *s=='_')) return false;
  for (;*s;++s) if (!(isalnum((unsigned char)*s) || *s=='_')) return false;
  return true;
}
bool contact(const Machine& m, int ref) {
  return ref > 0 ? m.values[ref-1] != 0 : m.values[-ref-1] == 0;
}
bool path(const Machine& m, int first, int second) {
  return first && contact(m,first) && (!second || contact(m,second));
}
}
const char* parse(const String& text, Program& p) {
  p = {};
  if (!text.startsWith("PLC1\n") || text.length()>4096) return "Invalid PLC program header or length.";
  bool written[maxTags]{}, verify=false;
  unsigned pos=5;
  while (pos<text.length()) {
    int nl=text.indexOf('\n',pos);
    unsigned end=nl<0 ? text.length() : (unsigned)nl;
    if (end==pos || end-pos>=128) return "Invalid PLC record length.";
    char line[128]; text.substring(pos,end).toCharArray(line,sizeof(line)); pos=end+1;
    char* save=nullptr; char* w[10]; int n=0;
    for (char* f=strtok_r(line," ",&save);f;f=strtok_r(nullptr," ",&save)) {
      if(n==10) return "Too many fields."; w[n++]=f;
    }
    if(!n) return "Empty PLC record.";
    long v[8]{};
    if (!strcmp(w[0],"T") && n==5) {
      if (p.nr || p.nt==maxTags || !ident(w[1]) || !integer(w[2],Memory,MotionSent,v[0]) ||
          !integer(w[3],0,48,v[1]) || !integer(w[4],0,20000000,v[2])) return "Invalid tag name, type or binding.";
      auto k=static_cast<Kind>(v[0]);
      if (physical(k) ? (!usablePin(v[1]) || (k==AnalogIn && v[1]>10)) : v[1]!=0) return "Choose a supported GPIO for this tag.";
      if (k==PwmOut ? v[2]<50 : v[2]!=0) return "PWM frequency must be 50 Hz to 20 MHz.";
      for (int i=0;i<p.nt;++i) if (!strcmp(p.tags[i].name,w[1]) || (physical(k) && p.tags[i].pin==v[1]))
        return "Tag names and GPIO bindings must be unique.";
      auto& t=p.tags[p.nt++]; strcpy(t.name,w[1]); t.kind=k;t.pin=v[1];t.hz=v[2];
    } else if (!strcmp(w[0],"R") && n==9) {
      if (p.nr==maxRungs || !integer(w[1],Coil,MoveStop,v[0]) || !integer(w[2],1,p.nt,v[1]))
        return "Invalid rung instruction or destination.";
      auto& r=p.rungs[p.nr++]; r.op=static_cast<Op>(v[0]);r.dest=v[1]-1;
      for(int i=0;i<4;++i) {
        if(!integer(w[3+i],-p.nt,p.nt,v[2+i])) return "Unknown contact tag.";
        r.contacts[i]=v[2+i];
      }
      if(!r.contacts[0] || (!r.contacts[2] && r.contacts[3])) return "Each branch needs a first contact.";
      if(!integer(w[7],0,p.nt,v[6]) || !integer(w[8],0,INT32_MAX,v[7])) return "Invalid reset tag or instruction parameter.";
      r.aux=v[6]; r.param=v[7]; Kind dest=p.tags[r.dest].kind;
      if(written[r.dest] || (dest!=Memory && !(r.op==Coil && output(dest)))) return "Each coil needs one writable destination.";
      written[r.dest]=true;
      if(r.aux && r.op!=Latch && r.op!=Count) return "Only latches and counters have a reset contact.";
      if((r.op==OnDelay || r.op==OffDelay) && (r.param<1 || r.param>86400000)) return "Timer preset must be 1 to 86400000 ms.";
      if(dest==PwmOut && (r.param<1 || r.param>100)) return "PWM coil duty must be 1 to 100 percent.";
      if(r.op==Above && (r.contacts[0]<1 || r.contacts[1] || r.contacts[2])) return "Comparison needs one non-inverted source.";
      if(r.op==Verify) { if(verify) return "Use one scope verification rung per program."; verify=true; }
      if(r.op>=MoveForward) {
        if(r.param>maxMotionSteps || (r.op==MoveStop && r.param)) return "Invalid Motion increment count.";
        p.ownsMotion=true;
      }
    } else if(!strcmp(w[0],"V") && n==5 && !p.probe) {
      if(!integer(w[1],1,10,v[0]) || !usablePin(v[0]) || !integer(w[2],1,24999,v[1]) ||
         !integer(w[3],v[1],24999,v[2]) || !integer(w[4],100,60000,v[3])) return "Invalid capture pin, frequency band or timeout.";
      p.probe=v[0];p.lowHz=v[1];p.highHz=v[2];p.timeout=v[3];
    } else return "Unrecognized PLC record.";
  }
  if(!p.nt || !p.nr || verify!=bool(p.probe)) return "Add tags and rungs. A verification rung requires capture settings.";
  for(int i=0;i<p.nt;++i) if(p.probe && p.tags[i].pin==p.probe) return "Keep the capture pin separate from PLC I/O.";
  return nullptr;
}
void sampleMotion(const Program& p, Machine& m, bool busy, bool complete, uint32_t sent) {
  // A one-step move may finish entirely between scans. Give a completion
  // counter a low scan before presenting completion of the new move.
  for(int i=0;i<p.nt;++i) {
    switch(p.tags[i].kind) {
      case MotionBusy: m.values[i]=busy; break;
      case MotionDone: m.values[i]=complete && !m.motionStarted; break;
      case MotionSent: m.values[i]=sent; break;
      default: break;
    }
  }
  m.motionStarted=false;
}
void step(const Program& p, Machine& m, uint32_t now) {
  m.motionRequest=NoMove;
  for(int i=0;i<p.nt;++i) {
    switch(p.tags[i].kind) {
      case Button: m.values[i]=(m.pulses>>i)&1; break;
      case Hertz: m.values[i]=uint32_t(m.measuredHz); break;
      case SignalValid: m.values[i]=m.sampled && m.valid; break;
      case CaptureTime: m.values[i]=m.sampledAt; break;
      default: break;
    }
  }
  m.pulses=0;
  for(int i=0;i<p.nr;++i) {
    const Rung& r=p.rungs[i]; Block& b=m.blocks[i];
    uint32_t& out=m.values[r.dest];
    bool in=path(m,r.contacts[0],r.contacts[1]) || path(m,r.contacts[2],r.contacts[3]);
    bool reset=r.aux && m.values[r.aux-1];
    b.power=in;
    switch(r.op) {
      case Coil: out=in ? (p.tags[r.dest].kind==PwmOut ? r.param : 1) : 0; break;
      case Latch: out=!reset && (in || out); break;
      case Rising: out=in && !b.prev; break;
      case Count: if(reset) out=0; else if(in && !b.prev && out<UINT32_MAX) ++out; break;
      case Above: {
        int source=r.contacts[0]-1;
        out=p.tags[source].kind==Hertz ? m.measuredHz>r.param : m.values[source]>r.param;
        break;
      }
      case OnDelay:
        if(in && !b.prev) b.since=now;
        out=in && now-b.since>=r.param; break;
      case OffDelay:
        if(in) {out=1;b.timing=false;}
        else if(b.prev) {b.since=now;b.timing=true;}
        if(b.timing && now-b.since>=r.param) {out=0;b.timing=false;}
        break;
      case Verify:
        if(!in) {
          if(b.prev) ++m.ticket;
          m.pending=false;out=0;
        } else if(!b.prev) {
          ++m.ticket; m.requestedAt=now; m.pending=true; m.sampled=false;m.valid=false;m.measuredHz=0;m.sampledAt=0;out=0;
        } else if(!out) {
          if(now-m.requestedAt>=p.timeout) {m.reason="Feedback timeout"; m.state=Fault;}
          else if(m.sampled && m.valid && m.measuredHz>=p.lowHz && m.measuredHz<=p.highHz) {
            out=1;m.pending=false;
          }
        }
        break;
      case Trip: out=in; if(in) {m.reason=p.tags[r.dest].name;m.state=Fault;} break;
      case MoveForward: case MoveReverse: case MoveStop:
        out=in && !b.prev;
        if(r.op==MoveStop && in) m.motionRequest=HaltMove;
        else if(out && m.motionRequest!=HaltMove) {
          if(m.motionRequest!=NoMove) m.motionRequest=ConflictingMoves;
          else m.motionRequest=r.op==MoveForward ? ForwardMove : ReverseMove;
          m.motionSteps=r.param;
        }
        break;
    }
    b.prev=in;
    if(m.state==Fault) break;
  }
}
}
