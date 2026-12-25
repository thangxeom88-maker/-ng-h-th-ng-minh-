// logic.h - Phat hien te nga (MPU6050) va logic canh bao nhieu lop. Thuan C++.
#pragma once
#include <stdint.h>
#include <math.h>

// ---------------- Phat hien te nga ----------------
// Hai duong xac nhan:
//  (a) roi tu do -> va dap -> nam yen
//  (b) va dap rat manh (khong thay roi tu do) -> nam yen VA co tay doi huong ro rang
// Do lech chuan trong luc nam yen va goc doi huong deu duoc kiem tra truoc khi bao.
struct FallParams {
  float freeFallG = 0.50f;      // |a| duoi muc nay = roi tu do
  uint32_t freeFallMs = 80;     // phai keo dai it nhat
  float impactG = 1.80f;        // va dap sau roi tu do
  float bigImpactG = 2.80f;     // va dap manh khong can roi tu do
  uint32_t impactWindowMs = 1000;
  uint32_t settleMs = 800;      // bo qua dao dong ngay sau va dap
  uint32_t stillMs = 2000;      // thoi gian nam yen de xac nhan
  float stillStdG = 0.12f;      // do lech chuan toi da khi nam yen
  uint32_t stillWaitMs = 4000;  // phai nam yen trong khoang nay sau va dap
  float tiltDeg = 25.0f;        // goc doi huong toi thieu cho duong (b), duong (a) can mot nua; 0 = bo kiem tra
  // muc nhay: 0 = thap (it bao nham), 1 = vua, 2 = cao, 3 = toi da (mac dinh, de bao nham nhat)
  static FallParams preset(int level) {
    FallParams p;
    if (level <= 0) {
      p.freeFallG = 0.40f; p.freeFallMs = 100; p.impactG = 2.0f; p.bigImpactG = 3.5f;
      p.stillMs = 2500; p.stillStdG = 0.10f; p.tiltDeg = 35.0f;
    } else if (level == 2) {
      // Nhay nhat ma van khong bao khi dang di bo / chay roi dung lai (theo mo phong).
      p.freeFallG = 0.70f; p.freeFallMs = 40; p.impactG = 1.15f; p.bigImpactG = 2.40f;
      p.impactWindowMs = 2000; p.settleMs = 300; p.stillMs = 1000; p.stillStdG = 0.15f; p.tiltDeg = 0;
    } else if (level >= 3) {
      // Nhay toi da: bat ca cu "roi" rat nong (|a| < 0,85 g trong 20 ms), va dap tu 1,15 g,
      // hoac mot cu giat 1,5 g, roi nam yen 1 s. Khong can doi huong tay.
      // Doi lai: di bo/chay roi dung lai, vay tay, vo tay, ngoi phich xuong cung co the bi bao.
      p.freeFallG = 0.85f; p.freeFallMs = 20; p.impactG = 1.15f; p.bigImpactG = 1.50f;
      p.impactWindowMs = 2000; p.settleMs = 300; p.stillMs = 1000; p.stillStdG = 0.15f; p.tiltDeg = 0;
    }
    return p;
  }
};

class FallDetector {
 public:
  void begin(const FallParams& p) {
    P = p; st = IDLE; pos = n = 0; t = ffStart = impact = 0;
    sum = sum2 = 0; viaFreeFall = false;
    gx = gy = 0; gz = 1; haveG = false; px = py = 0; pz = 1; sx = sy = sz = 0; sn = 0;
  }
  void setParams(const FallParams& p) { P = p; st = IDLE; ffStart = 0; }
  // goi khoang 50 lan/s; tra ve true MOT lan khi xac nhan nghi te nga
  bool update(float ax, float ay, float az, uint32_t now) {
    const float a = sqrtf(ax * ax + ay * ay + az * az);
    // do lech chuan |a| trong 1 s (50 mau)
    if (n == W) { sum -= buf[pos]; sum2 -= double(buf[pos]) * buf[pos]; }
    else ++n;
    buf[pos] = a; sum += a; sum2 += double(a) * a; pos = (pos + 1) % W;
    switch (st) {
      case IDLE:
        // huong trong luc (loc thong thap ~1 s) truoc su kien
        if (!haveG) { gx = ax; gy = ay; gz = az; haveG = true; }
        else if (a > 0.7f && a < 1.3f) { gx += (ax - gx) * 0.02f; gy += (ay - gy) * 0.02f; gz += (az - gz) * 0.02f; }
        if (a > P.bigImpactG) { hit(now, false); break; }
        if (a < P.freeFallG) {
          if (!ffStart) { ffStart = now; px = gx; py = gy; pz = gz; }
          if (now - ffStart >= P.freeFallMs) { st = FREEFALL; t = now; }
        } else ffStart = 0;
        break;
      case FREEFALL:
        if (a > P.impactG) hit(now, true);
        else if (now - t > P.impactWindowMs) { st = IDLE; ffStart = 0; }
        break;
      case IMPACT:
        if (now - t >= P.settleMs) { st = STILL; t = now; sx = sy = sz = 0; sn = 0; }
        break;
      case STILL:
        sx += ax; sy += ay; sz += az; sn++;
        // cua so do lech chuan dai 1 s: chi xet khi cua so da nam tron trong giai doan nam yen.
        // Con cu dong (lan, chong tay day...) thi dem lai, cho toi da stillWaitMs sau va dap.
        if (now - t >= 1000 && motionStd() > P.stillStdG) {
          if (now - impact > P.settleMs + P.stillWaitMs) { st = IDLE; ffStart = 0; }
          else { t = now; sx = sy = sz = 0; sn = 0; }
        }
        else if (now - t >= P.stillMs && now - t >= 1000) {
          st = IDLE; ffStart = 0;
          lastTilt = tiltFromPre();
          const float need = viaFreeFall ? 0.5f * P.tiltDeg : P.tiltDeg;
          if (P.tiltDeg <= 0 || lastTilt >= need) return true;
        }
        break;
    }
    return false;
  }
  float motionStd() const {
    if (n < 2) return 0;
    const double m = sum / n, v = sum2 / n - m * m;
    return v > 0 ? (float)sqrt(v) : 0.0f;
  }
  uint32_t impactAt() const { return impact; }   // thoi diem va dap cua lan xac nhan gan nhat
  float tilt() const { return lastTilt; }        // goc doi huong cua lan kiem tra gan nhat (do)
  bool lastViaFreeFall() const { return viaFreeFall; }
 private:
  void hit(uint32_t now, bool ff) {
    if (!ff) { px = gx; py = gy; pz = gz; }      // duong (b): huong ngay truoc va dap
    viaFreeFall = ff; st = IMPACT; t = impact = now;
  }
  float tiltFromPre() const {
    if (sn == 0) return 0;
    const float qx = sx / sn, qy = sy / sn, qz = sz / sn;
    const float na = sqrtf(px * px + py * py + pz * pz), nb = sqrtf(qx * qx + qy * qy + qz * qz);
    if (na < 0.3f || nb < 0.3f) return 0;
    float c = (px * qx + py * qy + pz * qz) / (na * nb);
    c = c > 1 ? 1 : (c < -1 ? -1 : c);
    return acosf(c) * 57.29578f;
  }
  enum { IDLE, FREEFALL, IMPACT, STILL } st = IDLE;
  static const int W = 50;
  float buf[W]; int pos = 0, n = 0; double sum = 0, sum2 = 0;
  uint32_t t = 0, ffStart = 0, impact = 0;
  bool viaFreeFall = false, haveG = false;
  float gx = 0, gy = 0, gz = 1, px = 0, py = 0, pz = 1, sx = 0, sy = 0, sz = 0, lastTilt = 0;
  int sn = 0;
  FallParams P;
};

// ---------------- Logic canh bao ----------------
enum AlertType { AL_HR_LOW, AL_HR_HIGH, AL_SPO2_LOW, AL_TEMP, AL_GSR, AL_BP, AL_FALL, AL_COUNT };

struct AlertParams {
  float hrLo = 50, hrHi = 120, spo2Lo = 92, tempDelta = 2.0f, gsrRel = 50, bpSys = 140, bpDia = 90;
  int nWin = 10;                        // so cua so vuot nguong lien tiep truoc khi gui Telegram/Sheets
  int localWin = 3;                     // so cua so lien tiep truoc khi bip/nhap nhay tai cho
  uint32_t cooldownMs = 10UL * 60 * 1000;
  uint32_t fallCooldownMs = 2UL * 60 * 1000;
};

struct Reading {                        // ket qua cua mot cua so 1 s
  bool ppgValid = false; float hr = NAN, spo2 = NAN;
  bool tempValid = false; float temp = NAN, tempBase = NAN;
  bool gsrValid = false; float gsrRel = NAN;
  bool bpValid = false; float sys = NAN, dia = NAN;
};

class AlertEngine {
 public:
  void begin(const AlertParams& p) { P = p; clearSession(); for (int i = 0; i < AL_COUNT; i++) sent[i] = false; }
  void clearSession() {
    for (int i=0;i<AL_COUNT;i++) cnt[i]=0;
    active=latched=0; rising=false;
  }
  uint16_t warnings() const { return active; }
  bool buzz() const { return rising; }
  const AlertParams& params() const { return P; }
  void setParams(const AlertParams& p) { P = p; }
  // tra ve so canh bao vua phat, ghi vao out[]
  int evaluate(const Reading& r, uint32_t now, AlertType* out, int maxOut) {
    int k = 0;
    active=0; rising=false;
    step(AL_HR_LOW,  r.ppgValid && !isnan(r.hr),   r.hr < P.hrLo, now, out, k, maxOut);
    step(AL_HR_HIGH, r.ppgValid && !isnan(r.hr),   r.hr > P.hrHi, now, out, k, maxOut);
    step(AL_SPO2_LOW,r.ppgValid && !isnan(r.spo2), r.spo2 < P.spo2Lo, now, out, k, maxOut);
    step(AL_TEMP,    r.tempValid && !isnan(r.tempBase), fabsf(r.temp - r.tempBase) > P.tempDelta, now, out, k, maxOut);
    step(AL_GSR,     r.gsrValid && !isnan(r.gsrRel), r.gsrRel > P.gsrRel, now, out, k, maxOut);
    step(AL_BP,      r.bpValid, r.sys >= P.bpSys || r.dia >= P.bpDia, now, out, k, maxOut);
    return k;
  }
  bool fall(uint32_t now) {             // te nga: phat ngay, chi chong gui lap
    if (sent[AL_FALL] && now - last[AL_FALL] < P.fallCooldownMs) return false;
    sent[AL_FALL] = true; last[AL_FALL] = now; return true;
  }
  int count(AlertType t) const { return cnt[t]; }
 private:
  uint16_t active=0, latched=0;
  bool rising=false;
  void step(AlertType t, bool valid, bool over, uint32_t now, AlertType* out, int& k, int maxOut) {
    // Canh bao tai cho (OLED, buzzer) sau localWin cua so lien tiep; mau khong hop le
    // khong lam bip lai. Gui Telegram/Sheets sau nWin cua so + thoi gian nghi cooldown.
    const uint16_t bit=1u<<t;
    if (!valid) { cnt[t] = 0; return; }            // mau loi: dat lai bo dem, giu trang thai chot
    if (!over)  { cnt[t] = 0; latched &= ~bit; return; }
    if (cnt[t] < 30000) ++cnt[t];
    const int local = P.localWin < 1 ? 1 : P.localWin;
    if (cnt[t] >= local) {
      active |= bit;
      if (!(latched & bit)) rising = true;
      latched |= bit;
    }
    if (cnt[t] < P.nWin) return;
    if (sent[t] && now - last[t] < P.cooldownMs) return;
    sent[t] = true; last[t] = now;
    if (k < maxOut) out[k++] = t;
  }
  AlertParams P;
  int cnt[AL_COUNT]; bool sent[AL_COUNT]; uint32_t last[AL_COUNT];
};
