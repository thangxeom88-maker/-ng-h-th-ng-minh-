// ppg.h - Xu ly tin hieu PPG cua MAX30102: nhip tim, SpO2, chi so chat luong (SQI),
// dac trung dang song cho mo hinh huyet ap. Thuan C++, khong phu thuoc Arduino.
#pragma once
#include <stdint.h>
#include <math.h>

// Bo loc bac 2 (Direct Form II transposed), he so theo RBJ cookbook
struct Biquad {
  float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
  void design(bool highpass, float fs, float fc, float q = 0.7071f);
  inline float step(float x) {
    float y = b0 * x + z1;
    z1 = b1 * x - a1 * y + z2;
    z2 = b2 * x - a2 * y;
    return y;
  }
  void reset() { z1 = z2 = 0; }
  void resetHighpass(float x0) { z1 = -b0 * x0; z2 = b2 * x0; }  // dau ra = 0 voi dau vao khong doi x0
};

struct PpgParams {
  float fs = 100;            // mau/s sau khi MAX30102 lay trung binh
  int winSec = 4;            // do dai cua so (s)
  float contactDcMin = 50000;// muc DC hong ngoai toi thieu = co tiep xuc da
  float piMin = 0.05f;       // chi so tuoi mau toi thieu (%)
  float rrCvMax = 0.15f;     // he so bien thien T_RR toi da
  float motionStdMax = 0.08f;// do lech chuan gia toc toi da (g)
  float hrMin = 40, hrMax = 180;
  float spo2A = -45.060f, spo2B = 30.354f, spo2C = 94.845f;  // SpO2 = A*R^2 + B*R + C
  float rMin = 0.3f, rMax = 1.5f;
};

enum : uint8_t {
  PPG_NO_CONTACT = 1, PPG_SETTLING = 2, PPG_FEW_BEATS = 4, PPG_IRREGULAR = 8,
  PPG_LOW_PI = 16, PPG_MOTION = 32, PPG_BAD_R = 64
};

struct PpgResult {
  bool contact = false, valid = false;
  uint8_t reason = 0;        // cac bit PPG_* giai thich vi sao khong hop le
  float hr = NAN, spo2 = NAN, R = NAN, pi = NAN, rrCv = NAN, sqi = 0, dcIr = 0;
  float acPct = NAN;         // dao dong RMS cua IR sau loc (% so voi DC), khong phu thuoc viec bat nhip
  int beats = 0;
  float tUp = NAN, pw50 = NAN, ri = NAN;  // dac trung dang song (s, s, ti so)
};

class PpgProcessor {
 public:
  static const int MAXN = 512;
  void begin(const PpgParams& p);
  void push(uint32_t red, uint32_t ir);           // goi cho moi mau
  PpgResult compute(float motionStd) const;       // goi moi 1 s
  uint32_t total() const { return total_; }
  const PpgParams& params() const { return P; }

 private:
  PpgParams P;
  int N = 400;
  float rawR[MAXN], rawI[MAXN], fR[MAXN], fI[MAXN];
  int head = 0;                 // vi tri se ghi mau tiep theo
  uint32_t total_ = 0, sinceReset = 0;
  Biquad hpR, lpR, hpI, lpI;
  bool contact = false;
  int idx(int i) const { return (head - N + i + 2 * MAXN) % MAXN; }  // i = 0 (cu nhat) .. N-1 (moi nhat)
};
