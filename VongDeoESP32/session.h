#pragma once
#include <math.h>
#include <stdint.h>
#include "config.h"

// Sensor task. The IR channel remains enabled for contact detection only.
struct WearGate {
  bool on = false;
  unsigned consecutive = 0;
  unsigned flatSeconds = 0;
  float reflection = 0;
  uint32_t blockSum = 0;
  unsigned blockCount = 0, movingBlocks = 0;
  float previousBlock = 0;
  // A static reflecting object can exceed the normal contact level. Once
  // rejected, wait for a new edge or clear IR modulation before trying again.
  bool rejectFlat(bool weak, uint32_t ir) {
    if (!on || !weak) { flatSeconds=0; return false; }
    if (++flatSeconds < 15) return false;
    (void)ir;
    *this = WearGate{};
    reflection = -1.0f;          // do lai muc phan xa sau khi LED hong ngoai tro ve dong mac dinh
    return true;
  }
  bool sample(uint32_t ir) {
    if (!on && reflection < 0) {   // bo 30 mau dau (con o dong LED cu trong FIFO), lay trung binh 10 mau
      if (++blockCount <= 30) return false;
      blockSum += ir;
      if (blockCount < 40) return false;
      reflection = blockSum / 10.0f; previousBlock = reflection;
      blockSum = 0; blockCount = 0;
      if (reflection < PPG_CONTACT_DC_MIN) reflection = 0;   // khong con vat phan xa: nhan biet binh thuong
      return false;
    }
    if (!on && reflection > 0) {
      blockSum+=ir;
      if (++blockCount<10) return false;
      float level=blockSum/10.0f;
      blockSum=0; blockCount=0;
      if (level<PPG_CONTACT_DC_MIN) { *this=WearGate{}; return false; }
      if (previousBlock>0 && fabsf(level-previousBlock)>level*0.0008f) {
        if (movingBlocks<8) ++movingBlocks;
      } else if (movingBlocks) --movingBlocks;
      previousBlock=level;
      if (fabsf(level-reflection)<reflection*0.035f && movingBlocks<3) {
        reflection+=(level-reflection)*0.02f;
        return false;
      }
      *this = WearGate{};
    }
    bool change = on ? ir < PPG_CONTACT_DC_MIN * 0.88f : ir >= PPG_CONTACT_DC_MIN;
    if (!change) { consecutive = 0; return false; }
    if (++consecutive < unsigned(on ? PPG_FS * 7 / 10 : PPG_FS * 4 / 10)) return false;
    on = !on;
    consecutive = flatSeconds = 0;
    return true;
  }
};

enum class Phase : uint8_t { Idle, Motion, Settling, Weak, Live, Mean };
struct SessionView {
  Phase phase = Phase::Idle;
  uint8_t stableSec = 0, seconds = 0, nHr = 0, nSp = 0;
  float hr = NAN, sp = NAN, temp = NAN, mv = NAN, rel = NAN;
  uint16_t warning = 0;
  bool worn() const { return phase != Phase::Idle; }
  bool accepted() const { return phase == Phase::Live || phase == Phase::Mean; }
};

// A new block begins with each confirmed wear edge. Values do not survive removal.
class Session {
  static constexpr uint32_t WAIT = 3000, PERIOD = 30000;
  static constexpr uint8_t GRACE = 2;   // so cua so loi lien tiep (khong do cu dong) duoc bo qua
  struct Point { uint32_t ms; float hr, sp, temp, mv, rel; };
  Point samples[32];
  int next=0, used=0;
  bool active=false, tracking=false, shown=false;
  uint8_t bad=0;
  float lastHr=NAN, lastSp=NAN;
  uint32_t start=0, goodFrom=0, last=0;
  struct Mean {
    double sum=0;
    uint8_t n=0;
    void add(float a) { if (isfinite(a)) { sum+=a; ++n; } }
    float get() const { return n ? float(sum/n) : NAN; }
  };
 public:
  void reset() { active=tracking=shown=false; used=next=0; bad=0; lastHr=lastSp=NAN; }
  SessionView update(uint32_t now, bool worn, bool moving, bool warming,
                     bool usable, float hr, float sp, float temp, float mv, float rel) {
    SessionView v;
    if (!worn) { reset(); return v; }
    if (!active) { start=now; active=true; }
    if (now-last>1600) tracking=false;
    last=now;
    v.seconds = now-start < PERIOD ? (now-start)/1000 : 30;
    v.temp=temp; v.mv=mv; v.rel=rel;
    usable = usable && isfinite(hr);
    // Mot cua so loi le (truot mot nhip, nhieu ngan) khong bat dem lai tu dau: giu so cu toi da GRACE cua so.
    if (!moving && !usable && !warming && tracking && bad < GRACE) {
      ++bad;
      v.stableSec = now-goodFrom >= WAIT ? WAIT/1000 : (now-goodFrom)/1000;
      if (shown) { v.phase=Phase::Live; v.hr=lastHr; v.sp=lastSp; v.nHr=0; }
      else v.phase=Phase::Settling;
      return v;
    }
    if (moving || (!usable && !warming)) {
      tracking=false; shown=false; bad=0;
      v.phase=moving ? Phase::Motion : Phase::Weak;
      return v;
    }
    if (usable) bad=0;
    // The optical filter's five-second warmup overlaps the stillness timer.
    if (!tracking) { tracking=true; goodFrom=now; }
    v.stableSec = now-goodFrom >= WAIT ? WAIT/1000 : (now-goodFrom)/1000;
    if (now-goodFrom < WAIT || !usable || warming) {
      v.phase=Phase::Settling;
      return v;
    }
    samples[next]={now,hr,sp,temp,mv,rel};
    next=(next+1)%32;
    if (used<32) ++used;
    Mean h,o,t,g,r;
    for (int i=0;i<used;i++) {
      const Point& q=samples[i];
      if (now-q.ms >= PERIOD) continue;
      h.add(q.hr); o.add(q.sp); t.add(q.temp); g.add(q.mv); r.add(q.rel);
    }
    v.nHr=h.n; v.nSp=o.n;
    v.phase = v.seconds==30 && h.n>=2 ? Phase::Mean : Phase::Live;
    if (v.phase==Phase::Mean) {
      v.hr=h.get(); v.sp=o.get(); v.temp=t.get(); v.mv=g.get(); v.rel=r.get();
    } else { v.hr=hr; v.sp=sp; }
    shown=true; lastHr=v.hr; lastSp=v.sp;
    return v;
  }
};
