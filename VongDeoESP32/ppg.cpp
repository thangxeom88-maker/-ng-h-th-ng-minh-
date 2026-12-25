// ppg.cpp - xem ppg.h
#include "ppg.h"

static float median(float* a, int n) {
  for (int i = 1; i < n; i++) {           // sap xep chen (n nho)
    float v = a[i]; int j = i - 1;
    while (j >= 0 && a[j] > v) { a[j + 1] = a[j]; j--; }
    a[j + 1] = v;
  }
  if (n == 0) return NAN;
  return (n & 1) ? a[n / 2] : 0.5f * (a[n / 2 - 1] + a[n / 2]);
}

void Biquad::design(bool highpass, float fs, float fc, float q) {
  const float w0 = 2.0f * (float)M_PI * fc / fs, c = cosf(w0), alpha = sinf(w0) / (2.0f * q);
  const float a0 = 1.0f + alpha;
  if (highpass) { b0 = (1 + c) / 2; b1 = -(1 + c); b2 = (1 + c) / 2; }
  else          { b0 = (1 - c) / 2; b1 = 1 - c;    b2 = (1 - c) / 2; }
  a1 = -2 * c; a2 = 1 - alpha;
  b0 /= a0; b1 /= a0; b2 /= a0; a1 /= a0; a2 /= a0;
  reset();
}

void PpgProcessor::begin(const PpgParams& p) {
  P = p;
  N = (int)(p.fs * p.winSec);
  if (N > MAXN) N = MAXN;
  // loc thong dai 0,5-5 Hz = thong cao 0,5 Hz noi tiep thong thap 5 Hz
  hpR.design(true, p.fs, 0.5f); hpI.design(true, p.fs, 0.5f);
  lpR.design(false, p.fs, 5.0f); lpI.design(false, p.fs, 5.0f);
  head = 0; total_ = 0; sinceReset = 0; contact = false;
  for (int i = 0; i < MAXN; i++) rawR[i] = rawI[i] = fR[i] = fI[i] = 0;
}

void PpgProcessor::push(uint32_t red, uint32_t ir) {
  const bool c = ir >= P.contactDcMin;
  if (c && !contact) {                    // vua co tiep xuc: khoi dong lai bo loc, tranh qua do
    hpR.resetHighpass((float)red); hpI.resetHighpass((float)ir);
    lpR.reset(); lpI.reset();
    sinceReset = 0;
  }
  contact = c;
  rawR[head] = (float)red; rawI[head] = (float)ir;
  fR[head] = lpR.step(hpR.step((float)red));
  fI[head] = lpI.step(hpI.step((float)ir));
  head = (head + 1) % MAXN;
  total_++; sinceReset++;
}

PpgResult PpgProcessor::compute(float motionStd) const {
  PpgResult r;
  // Cua so thich nghi: ngay sau khi bat dau tiep xuc, bo 1 s dau (bo loc dang qua do) va tinh tren
  // phan du lieu da co, toi thieu 2,5 s (2-3 nhip), thay vi cho du 4 s + 1 s.
  int M = N;
  const int settle = (int)P.fs;
  if (sinceReset < (uint32_t)(N + settle)) M = (int)sinceReset - settle;
  if (M > (int)total_) M = (int)total_;
  const int minM = (int)(2.5f * P.fs);
  auto at = [&](int i) { return (head - M + i + 2 * MAXN) % MAXN; };   // i = 0 (cu nhat) .. M-1 (moi nhat)

  double sR = 0, sI = 0;
  const int nDc = M > 0 ? M : (total_ < (uint32_t)N ? (int)total_ : N);
  for (int i = 0; i < nDc; i++) { const int k = (head - nDc + i + 2 * MAXN) % MAXN; sR += rawR[k]; sI += rawI[k]; }
  const float dcR = nDc ? (float)(sR / nDc) : 0, dcI = nDc ? (float)(sI / nDc) : 0;
  r.dcIr = dcI;
  r.contact = contact && dcI >= P.contactDcMin;
  if (!r.contact && nDc >= (int)P.fs) { r.reason = PPG_NO_CONTACT; return r; }
  if (M < minM) { r.reason = PPG_SETTLING; return r; }

  // dao dau: tam thu (nhieu mau, hap thu nhieu) thanh dinh duong
  static float s[MAXN], sr[MAXN];
  float mx = -1e30f;
  for (int i = 0; i < M; i++) { s[i] = -fI[at(i)]; sr[i] = -fR[at(i)]; if (s[i] > mx) mx = s[i]; }
  { double q = 0; for (int i = 0; i < M; i++) q += (double)s[i] * s[i];
    if (dcI > 0) r.acPct = (float)(sqrt(q / M) / dcI * 100.0); }
  if (!(mx > 0)) { r.reason = PPG_FEW_BEATS; return r; }

  // tim dinh: nguong = 50 % cua dinh lon THU HAI (mot gai nhieu don le khong day nguong len cao
  // lam mat ca cua so), khoang tro 0,3 s
  const int refr = (int)(0.3f * P.fs);
  float top1 = 0, top2 = 0;
  for (int i = 1, last = -refr; i < M - 1; i++) {
    if (s[i] > 0 && s[i] > s[i - 1] && s[i] >= s[i + 1] && i - last >= refr) {
      last = i;
      if (s[i] > top1) { top2 = top1; top1 = s[i]; } else if (s[i] > top2) top2 = s[i];
    }
  }
  const float thr = 0.5f * (top2 > 0 ? top2 : mx);
  int pk[48]; int np = 0;
  for (int i = 1; i < M - 1; i++) {
    if (s[i] > thr && s[i] > s[i - 1] && s[i] >= s[i + 1]) {
      if (np > 0 && i - pk[np - 1] < refr) { if (s[i] > s[pk[np - 1]]) pk[np - 1] = i; }
      else if (np < 48) pk[np++] = i;
    }
  }

  // khoang cach dinh T_RR trong mien sinh ly
  float rr[48], tmp[48]; int nrr = 0;
  const float rrMin = 60.0f / P.hrMax, rrMax = 60.0f / P.hrMin;
  for (int k = 1; k < np; k++) {
    float d = (pk[k] - pk[k - 1]) / P.fs;
    if (d >= rrMin && d <= rrMax) rr[nrr++] = d;
  }
  for (int k = 0; k < nrr; k++) tmp[k] = rr[k];
  const float rrMed = median(tmp, nrr);
  float keep[48]; int nk = 0;
  for (int k = 0; k < nrr; k++) if (fabsf(rr[k] - rrMed) <= 0.2f * rrMed) keep[nk++] = rr[k];
  r.beats = nk > 0 ? nk + 1 : 0;
  if (nk < 2) { r.reason |= PPG_FEW_BEATS; }
  else {
    double m = 0, v = 0;
    for (int k = 0; k < nk; k++) m += keep[k];
    m /= nk;
    for (int k = 0; k < nk; k++) v += (keep[k] - m) * (keep[k] - m);
    r.rrCv = (float)(sqrt(v / nk) / m);
    for (int k = 0; k < nk; k++) tmp[k] = keep[k];
    r.hr = 60.0f / median(tmp, nk);
    if (r.rrCv > P.rrCvMax) r.reason |= PPG_IRREGULAR;
  }

  // bien do tung nhip, R, va dac trung dang song
  float aI[48], aR[48], tu[48], pw[48], ri[48]; int na = 0, nri = 0;
  for (int k = 1; k < np; k++) {
    const int a = pk[k - 1], b = pk[k];
    const float rrS = (b - a) / P.fs;
    if (rrS < rrMin || rrS > rrMax) continue;
    int t = a; for (int i = a; i <= b; i++) if (s[i] < s[t]) t = i;   // chan song (day)
    const float amp = s[b] - s[t];
    if (!(amp > 0)) continue;
    aI[na] = amp; aR[na] = sr[b] - sr[t];
    tu[na] = (b - t) / P.fs;
    const float lvl = s[t] + 0.5f * amp;                               // do rong o 50 % bien do
    int L = b; while (L > t && s[L] >= lvl) L--;
    int Rr = b; const int lim = b + (int)(0.7f * rrS * P.fs) < M - 1 ? b + (int)(0.7f * rrS * P.fs) : M - 1;
    while (Rr < lim && s[Rr] >= lvl) Rr++;
    pw[na] = (Rr - L) / P.fs;
    na++;
    const int d0 = b + (int)(0.15f * rrS * P.fs), d1 = b + (int)(0.6f * rrS * P.fs);   // song tam truong
    if (d1 < M - 1) {
      int best = -1;
      for (int i = d0 > 1 ? d0 : 1; i <= d1; i++)
        if (s[i] > s[i - 1] && s[i] >= s[i + 1] && (best < 0 || s[i] > s[best])) best = i;
      if (best > 0) ri[nri++] = (s[best] - s[t]) / amp;
    }
  }
  if (na >= 2) {
    const float acI = median(aI, na), acR = median(aR, na);
    r.pi = acI / dcI * 100.0f;
    if (acR > 0 && dcR > 0) r.R = (acR / dcR) / (acI / dcI);
    r.tUp = median(tu, na); r.pw50 = median(pw, na);
    if (nri >= 2) r.ri = median(ri, nri);
    if (r.pi < P.piMin) r.reason |= PPG_LOW_PI;
    if (r.R >= P.rMin && r.R <= P.rMax) {
      float v = P.spo2A * r.R * r.R + P.spo2B * r.R + P.spo2C;
      r.spo2 = v > 100 ? 100 : (v < 70 ? 70 : v);
    } else r.reason |= PPG_BAD_R;
  } else r.reason |= PPG_FEW_BEATS;
  if (motionStd > P.motionStdMax) r.reason |= PPG_MOTION;

  // SQI 0..1: tich cac diem thanh phan
  auto clamp01 = [](float x) { return x < 0 ? 0.0f : (x > 1 ? 1.0f : x); };
  const float s1 = isnan(r.pi) ? 0 : clamp01(r.pi / (2 * P.piMin));
  const float s2 = isnan(r.rrCv) ? 0 : clamp01(1 - r.rrCv / (2 * P.rrCvMax));
  const float s3 = clamp01(1 - motionStd / (2 * P.motionStdMax));
  const float s4 = r.beats >= 3 ? 1.0f : 0.3f;
  r.sqi = s1 * s2 * s3 * s4;

  r.valid = (r.reason & ~PPG_BAD_R) == 0;
  if (!r.valid) { r.spo2 = NAN; }
  if (r.reason & PPG_BAD_R) r.spo2 = NAN;
  return r;
}
