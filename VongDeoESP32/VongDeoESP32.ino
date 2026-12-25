// =====================================================================
//  Vong deo theo doi suc khoe dung ESP32 - firmware
//  Cam bien: MAX30102 (PPG), CJMCU-30205 (nhiet do da), MPU6050 (gia toc, te nga), Grove GSR
//  Hien thi: OLED 1,3" I2C. Canh bao: buzzer qua S8050, Telegram. Luu tru: Google Sheets.
//  Nguyen mau hoc tap - nghien cuu, KHONG phai thiet bi y te.
//
//  Tac vu FreeRTOS:
//    sensor  (nhan 1, uu tien 3): doc MAX30102 100 Hz, MPU6050 50 Hz, MAX30205 + GSR 1 Hz, tinh cua so 1 s
//    logic   (nhan 1, uu tien 2): muc nen, uoc luong BP, canh bao, gom dong du lieu 10 s
//    display (nhan 0, uu tien 1): cap nhat OLED 2 Hz
//    buzzer  (nhan 0, uu tien 1): phat cac kieu bip
//    net     (nhan 0, uu tien 1): Wi-Fi, NTP, Telegram, Google Sheets   (net.cpp)
//    loop()  : lenh qua Serial 115200 (go HELP)
// =====================================================================
#include <Arduino.h>
#include <Wire.h>
#include <Preferences.h>
#include <stdarg.h>
#include <sys/time.h>
#include <esp_system.h>
#include "config.h"
#include "ppg.h"
#include "logic.h"
#include "drivers.h"
#include "display.h"
#include "dashboard.h"
#include "net.h"
#include <WiFi.h>
#include "state.h"

Snapshot live;
SemaphoreHandle_t liveMx, i2cMx;
volatile bool rawMode = false;
static volatile bool featMode = false, rebaseGsr = false;
static volatile int fallLevel = 3, fallLevelApplied = 3;   // muc nhay te nga (SET fallsens)
static QueueHandle_t winQ, fallQ, buzQ;

static Max30102 maxs;
static Max30205 tsen;
static Mpu6050 mpu;
static PpgProcessor ppg;
static FallDetector fall;
static AlertEngine alerts;
static Preferences prefs;
static volatile bool okOled = false;

struct WinMsg { PpgResult ppg; float temp; float gsrMv; float motion; uint32_t ms; bool worn, edge; };
struct FallMsg { uint32_t ms, impactMs; float tilt; bool worn, freeFall; };
static volatile bool measuring = false;
enum Beep : uint8_t { BEEP_SHORT, BEEP_ALERT, BEEP_FALL, BEEP_MANUAL };

void logmsg(const char* fmt, ...) {
  if (rawMode) return;
  char b[256];
  va_list ap; va_start(ap, fmt); vsnprintf(b, sizeof b, fmt, ap); va_end(ap);
  Serial.print(b);
}

// ---------------- cai dat luu trong NVS ----------------
static void loadSettings() {
  AlertParams a;
  prefs.begin("vongdeo", true);
  a.hrLo = prefs.getFloat("hrlo", a.hrLo);
  a.hrHi = prefs.getFloat("hrhi", a.hrHi);
  a.spo2Lo = prefs.getFloat("spo2lo", a.spo2Lo);
  a.tempDelta = prefs.getFloat("tdelta", a.tempDelta);
  a.gsrRel = prefs.getFloat("gsrrel", a.gsrRel);
  a.bpSys = prefs.getFloat("bpsys", a.bpSys);
  a.bpDia = prefs.getFloat("bpdia", a.bpDia);
  a.nWin = prefs.getInt("nwin", a.nWin);
  a.cooldownMs = (uint32_t)prefs.getInt("coolmin", a.cooldownMs / 60000) * 60000UL;
  a.localWin = prefs.getInt("localwin", a.localWin);
  fallLevel = prefs.getInt("fallsens", 3);
  prefs.end();
  alerts.begin(a);
}

static bool setSetting(const String& key, float v) {
  if (key == "fallsens" && (v < 0 || v > 3)) return false;
  if ((key == "nwin" || key == "localwin") && (v < 1 || v > 120)) return false;
  if (key == "coolmin" && (v < 0 || v > 1440)) return false;
  AlertParams a = alerts.params();
  if (key == "hrlo") a.hrLo = v; else if (key == "hrhi") a.hrHi = v; else if (key == "spo2lo") a.spo2Lo = v;
  else if (key == "tdelta") a.tempDelta = v; else if (key == "gsrrel") a.gsrRel = v;
  else if (key == "bpsys") a.bpSys = v; else if (key == "bpdia") a.bpDia = v;
  else if (key == "nwin") a.nWin = (int)v; else if (key == "coolmin") a.cooldownMs = (uint32_t)v * 60000UL;
  else if (key == "localwin") a.localWin = (int)v;
  else if (key == "fallsens") fallLevel = (int)v;
  else return false;
  prefs.begin("vongdeo", false);
  if (key == "nwin" || key == "coolmin" || key == "localwin" || key == "fallsens") prefs.putInt(key.c_str(), (int)v);
  else prefs.putFloat(key.c_str(), v);
  prefs.end();
  alerts.setParams(a);
  return true;
}

static void printSettings() {
  const AlertParams& a = alerts.params();
  logmsg("Nguong: hrlo=%.0f hrhi=%.0f spo2lo=%.0f tdelta=%.1f gsrrel=%.0f bpsys=%.0f bpdia=%.0f nwin=%d localwin=%d coolmin=%lu fallsens=%d\n",
       a.hrLo, a.hrHi, a.spo2Lo, a.tempDelta, a.gsrRel, a.bpSys, a.bpDia, a.nWin, a.localWin,
       (unsigned long)(a.cooldownMs / 60000), (int)fallLevel);
}

// ---------------- khoi tao / kiem tra module ----------------
static void initSensors(bool verbose) {
  if (!maxs.ok) maxs.begin();
  if (!tsen.ok) tsen.begin();
  if (!mpu.ok) mpu.begin();
  if (verbose) {
    logmsg("Kiem tra module I2C:\n");
    logmsg("  OLED      0x3C : %s\n", okOled ? "DAT" : "LOI");
    logmsg("  MAX30102  0x57 : %s\n", maxs.ok ? "DAT" : "LOI");
    logmsg("  MAX30205  0x%02X : %s\n", tsen.address, tsen.ok ? "DAT" : "LOI");
    logmsg("  MPU6050   0x68 : %s (WHO_AM_I=0x%02X)\n", mpu.ok ? "DAT" : "LOI", mpu.whoAmI);
  }
}

static void scanBus() {
  xSemaphoreTake(i2cMx, portMAX_DELAY);
  logmsg("Quet I2C:");
  int n = 0;
  for (uint8_t a = 1; a < 127; a++) if (i2cPresent(a)) { logmsg(" 0x%02X", a); n++; }
  xSemaphoreGive(i2cMx);
  logmsg("  (%d thiet bi; OLED 3C, MAX30205 48/4C, MAX30102 57, MPU6050 68)\n", n);
}

// ---------------- tac vu doc cam bien ----------------
static void sensorTask(void*) {
  static uint32_t red[32], ir[32];
  WearGate gate;
  uint32_t lastMpu=0, lastSlow=millis(), lastRetry=millis(), lastSample=millis();
  uint32_t lastIR=0, lastOnMs=0;
  bool changed=false;
  // tu chinh dong LED: do DC trong 0,3-1,3 s sau khi bat dau deo, roi dat dong de DC ~ LED_TARGET_DC
  uint32_t agcStart=0; double agcIr=0, agcRed=0; int agcN=0; bool agcPending=false;
  for (;;) {
    const uint32_t now=millis();
    float temp=NAN;
    bool sampled=false;
    if (xSemaphoreTake(i2cMx, pdMS_TO_TICKS(50)) == pdTRUE) {
      if (maxs.ok) {
        const int n=maxs.readFifo(red,ir,32);
        if(n>0) lastSample=now;
        for (int i=0;i<n;++i) {
          lastIR=ir[i];
          if (gate.sample(ir[i])) {
            changed=true;
            scopeReset();
            if(!maxs.redEnabled(gate.on)) gate.on=false;
            ppg.begin(ppg.params());
            agcPending = LED_AUTO && gate.on; agcStart=now; agcIr=agcRed=0; agcN=0;
            break;  // discard values collected before the LED change
          }
          if (gate.on) { ppg.push(red[i],ir[i]); scopePush(ir[i]); }
          if (agcPending && now-agcStart>=300) { agcIr+=ir[i]; agcRed+=red[i]; agcN++; }
          if (rawMode) Serial.printf("%lu,%lu,%lu\n",(unsigned long)(now-(n-1-i)*10),(unsigned long)red[i],(unsigned long)ir[i]);
        }
        if (agcPending && gate.on && now-agcStart>=1300 && agcN>=50) {
          agcPending=false;
          auto scale=[](uint8_t pa,double dc)->uint8_t{
            if (dc < 1000) return LED_PA_MAX;
            double v = pa * (LED_TARGET_DC / dc);
            if (v < LED_PA_MIN) v = LED_PA_MIN; if (v > LED_PA_MAX) v = LED_PA_MAX;
            return (uint8_t)lround(v);
          };
          const double dI=agcIr/agcN, dR=agcRed/agcN;
          const uint8_t nIr=scale(maxs.irPa,dI), nRed=scale(maxs.redPa,dR);
          // chi doi khi lech > 15 %: moi lan doi phai khoi dong lai bo loc
          if (abs((int)nIr-(int)maxs.irPa)*100 > 15*maxs.irPa || abs((int)nRed-(int)maxs.redPa)*100 > 15*maxs.redPa) {
            maxs.setLeds(nRed,nIr);
            ppg.begin(ppg.params());
            scopeReset();
            logmsg("# LED: DC IR %.0f, do %.0f -> dong IR %.1f mA, do %.1f mA\n", dI, dR, nIr*0.2f, nRed*0.2f);
          }
        }
        if (now-lastSample>800) {
          maxs.ok=false;
          scopeReset();
          changed=gate.on;
          gate=WearGate{};
          lastIR=0;
        }
      }
      if (gate.on) lastOnMs=now;
      if (fallLevelApplied != fallLevel) { fallLevelApplied = fallLevel; fall.setParams(FallParams::preset(fallLevel)); }
      // Te nga duoc theo doi ca khi vong vua tuot khoi tay: va dap lam lech cam bien
      // quang hoc la chuyen thuong gap. Chi bao neu luc va dap vong con dang deo.
      if (mpu.ok && now-lastMpu>=20) {
        lastMpu=now;
        float ax,ay,az;
        if (!mpu.read(ax,ay,az)) { if (!i2cPresent(ADDR_MPU6050)) mpu.ok=false; }
        else if (fall.update(ax,ay,az,now)) {
          FallMsg f{};
          f.ms = now; f.impactMs = fall.impactAt(); f.tilt = fall.tilt(); f.freeFall = fall.lastViaFreeFall();
          // dang deo tai thoi diem va dap (hoac vong roi khoi tay ngay sau va dap)
          f.worn = lastOnMs != 0 && (int32_t)(f.impactMs - lastOnMs) <= 200;
          xQueueSend(fallQ,&f,0);
        }
      }
      if (now-lastRetry>=5000) {
        lastRetry=now;
        if (!maxs.ok) lastSample=now;
        if (!maxs.ok || !tsen.ok || !mpu.ok) initSensors(false);
      }
      sampled = changed || now-lastSlow>=1000;
      if (sampled && gate.on && tsen.ok) tsen.read(temp);
      xSemaphoreGive(i2cMx);
    }
    if (sampled) {
      lastSlow=now;
      WinMsg w{};
      w.worn=gate.on;
      w.edge=changed;
      changed=false;
      w.motion=gate.on && mpu.ok ? fall.motionStd() : 0;
      if (gate.on) w.ppg=ppg.compute(w.motion);
      else w.ppg.reason=PPG_NO_CONTACT;
      // "Vat phan xa khong co mach" chi khi tin hieu gan nhu phang hoan toan; da that du yeu van dao dong.
      const bool flat=w.motion<=MOTION_STD_MAX_G && !(w.ppg.reason & PPG_SETTLING)
                      && !w.ppg.valid && isfinite(w.ppg.acPct) && w.ppg.acPct<FLAT_AC_PCT;
      if (gate.rejectFlat(flat,lastIR)) {
        scopeReset();
        xSemaphoreTake(i2cMx,portMAX_DELAY);
        maxs.redEnabled(false);
        xSemaphoreGive(i2cMx);
        agcPending=false;
        w.edge=true; w.worn=false;
        w.ppg=PpgResult{}; w.ppg.reason=PPG_NO_CONTACT;
        logmsg("# IR: no pulse, waiting for new contact\n");
      }
      if (!gate.on || !w.ppg.dcIr) w.ppg.dcIr=lastIR;
      w.temp=temp;
      w.gsrMv=gate.on ? readGsrMv(PIN_GSR) : NAN;
      w.ms=now;
      xQueueSend(winQ,&w,0);
      if (gate.on && featMode && !rawMode)
        Serial.printf("F,%lu,%.1f,%.4f,%.4f,%.3f,%.2f,%d\n",(unsigned long)now,w.ppg.hr,w.ppg.tUp,w.ppg.pw50,w.ppg.ri,w.ppg.sqi,w.ppg.valid ? 1 : 0);
    }
    vTaskDelay(pdMS_TO_TICKS(10));
  }
}

// ---------------- tac vu logic ----------------
static const char* alertName(AlertType t) {
  switch (t) {
    case AL_HR_LOW: return "Nhịp tim thấp";
    case AL_HR_HIGH: return "Nhịp tim cao";
    case AL_SPO2_LOW: return "SpO₂ thấp";
    case AL_TEMP: return "Nhiệt độ da thay đổi bất thường";
    case AL_GSR: return "Điện dẫn da tăng mạnh";
    case AL_BP: return "Huyết áp ước lượng cao";
    default: return "Nghi ngờ té ngã";
  }
}
static const char* alertShort(AlertType t) {   // cho OLED, khong dau
  switch (t) {
    case AL_HR_LOW: return "HR THAP"; case AL_HR_HIGH: return "HR CAO"; case AL_SPO2_LOW: return "SPO2 THAP";
    case AL_TEMP: return "NHIET DO"; case AL_GSR: return "GSR"; case AL_BP: return "HA CAO"; default: return "TE NGA";
  }
}

static void raiseAlert(AlertType t, const char* value, float sqi, uint32_t now) {
  char ts[24], msg[400];
  netTimestamp(ts, sizeof ts);
  const AlertParams& a = alerts.params();
  if (t == AL_FALL)
    snprintf(msg, sizeof msg, "⚠️ CẢNH BÁO: %s\n%s\nThời điểm: %s\nThiết bị: %s – nguyên mẫu, không phải thiết bị y tế",
             alertName(t), value, ts, DEVICE_ID);
  else
    snprintf(msg, sizeof msg, "⚠️ CẢNH BÁO: %s\nGiá trị: %s (vượt ngưỡng trong %d cửa sổ đo liên tiếp)\nThời điểm: %s\nChất lượng tín hiệu: SQI %.2f\nThiết bị: %s – nguyên mẫu, không phải thiết bị y tế",
             alertName(t), value, a.nWin, ts, sqi, DEVICE_ID);
  if (t == AL_FALL) {
    const uint8_t pat = BEEP_FALL;
    xQueueSend(buzQ, &pat, 0);
  }
  netQueueTelegram(msg);
  if (t == AL_FALL) {
    xSemaphoreTake(liveMx, portMAX_DELAY);
    strlcpy(live.alert, alertShort(t), sizeof live.alert); live.alertMs = now;
    xSemaphoreGive(liveMx);
  }
  logmsg("# CANH BAO %s: %s\n", alertShort(t), value);
}

static float medianOf(float* a, int n) {
  int m = 0;
  for (int i = 0; i < n; i++) if (isfinite(a[i])) a[m++] = a[i];   // bo NaN truoc khi sap xep
  n = m;
  if (n == 0) return NAN;
  for (int i = 1; i < n; i++) { float v = a[i]; int j = i - 1; while (j >= 0 && a[j] > v) { a[j + 1] = a[j]; j--; } a[j + 1] = v; }
  return (n & 1) ? a[n / 2] : 0.5f * (a[n / 2 - 1] + a[n / 2]);
}

static void logicTask(void*) {
  uint32_t boot = millis();
  static Session session;
  float tempBase = NAN, gsrBase = NAN; double gsrAcc = 0; int gsrN = 0; uint32_t gsrStart = boot;
  // gom dong 10 s
  float aHr[12], aSp[12], aT[12], aG[12], aGr[12], aS[12], aD[12], aQ[12]; int nHr = 0, nSp = 0, nT = 0, nG = 0, nGr = 0, nS = 0, nQ = 0;
  uint16_t flags = 0; uint32_t rowStart = boot;
  WinMsg w; FallMsg fm;
  for (;;) {
    if (xQueueReceive(fallQ, &fm, 0) == pdTRUE) {
      logmsg("# Su kien te nga: %s, nghieng %.0f do, %s\n", fm.freeFall ? "roi tu do + va dap" : "va dap manh",
             fm.tilt, fm.worn ? "dang deo" : "khong deo -> bo qua");
      if (fm.worn && alerts.fall(fm.ms)) {
        char v[160];
        snprintf(v, sizeof v, "Gia tốc cho thấy %s, sau đó nằm yên (tay đổi hướng %.0f°). Hãy kiểm tra người đeo.",
                 fm.freeFall ? "rơi rồi va đập" : "va đập mạnh", fm.tilt);
        raiseAlert(AL_FALL, v, 0, fm.ms);
      }
    }
    if (xQueueReceive(winQ, &w, pdMS_TO_TICKS(100)) != pdTRUE) continue;
    const uint32_t now = w.ms;
    if (w.edge || measuring != w.worn) {
      measuring = w.worn;
      boot=gsrStart=rowStart=now;
      session.reset();
      tempBase=gsrBase=NAN; gsrAcc=0; gsrN=0;
      nHr=nSp=nT=nG=nGr=nS=nQ=0; flags=0;
      alerts.clearSession();
      xSemaphoreTake(liveMx,portMAX_DELAY);
      if (!(live.alert[0] && !strcmp(live.alert,"TE NGA") && now-live.alertMs<60000)) live.alert[0]=0;
      xSemaphoreGive(liveMx);
      logmsg("# %s\n",w.worn ? "WEAR" : "IDLE");
    }
    if (!w.worn) {
      xSemaphoreTake(liveMx,portMAX_DELAY);
      char keepAlert[sizeof live.alert]; strlcpy(keepAlert, live.alert, sizeof keepAlert);
      const uint32_t keepMs=live.alertMs;
      live=Snapshot{};
      if (keepAlert[0] && !strcmp(keepAlert,"TE NGA") && now-keepMs<60000) { strlcpy(live.alert,keepAlert,sizeof live.alert); live.alertMs=keepMs; }
      live.sampleMs=now;
      live.okOled=okOled;
      live.ppg=w.ppg;
      live.okMax=maxs.ok; live.okTemp=tsen.ok; live.okMpu=mpu.ok;
      live.wifi=netWifiUp(); live.timeOk=netTimeOk();
      xSemaphoreGive(liveMx);
      continue;
    }

    // nhiet do da: cho on dinh, muc nen cap nhat cham (~10 phut)
    const bool tStable = !isnan(w.temp) && now - boot >= TEMP_SETTLE_MS;
    if (tStable) {
      if (isnan(tempBase)) tempBase = w.temp;
      else if (alerts.count(AL_TEMP) == 0) tempBase += (w.temp - tempBase) / 600.0f;
    }

    // GSR: lay muc nen trong GSR_BASE_MS dau (hoac sau lenh BASE)
    const bool gsrContact = w.gsrMv > 20 && w.gsrMv < GSR_OPEN_MV;
    if (rebaseGsr) { rebaseGsr = false; gsrBase = NAN; gsrAcc = 0; gsrN = 0; gsrStart = now; logmsg("# Lay lai muc nen GSR, hay deo yen 60 s\n"); }
    if (isnan(gsrBase)) {
      if (gsrContact && w.motion <= MOTION_STD_MAX_G) { gsrAcc += w.gsrMv; gsrN++; }
      if (now - gsrStart >= GSR_BASE_MS && gsrN >= 20) { gsrBase = (float)(gsrAcc / gsrN); logmsg("# Muc nen GSR = %.0f mV\n", gsrBase); }
    }
    const float gsrRel = (!isnan(gsrBase) && gsrContact) ? GSR_REL_SIGN * (gsrBase - w.gsrMv) / gsrBase * 100.0f : NAN;

    const bool moving=w.motion>MOTION_STD_MAX_G || (w.ppg.reason & PPG_MOTION);
    SessionView view=session.update(now,true,moving,w.ppg.reason & PPG_SETTLING,
      w.ppg.valid,w.ppg.hr,w.ppg.spo2,w.temp,gsrContact ? w.gsrMv : NAN,gsrRel);
    const bool accepted=view.accepted();

    // huyet ap uoc luong (chi khi da bat mo hinh)
    float sys = NAN, dia = NAN;
#if BP_MODEL_ENABLED
    const PpgResult& p = w.ppg;
    if (accepted && !isnan(p.tUp) && !isnan(p.pw50) && !isnan(p.ri)) {
      const float x[5] = {1, p.tUp, p.pw50, p.hr, p.ri};
      sys = 0; dia = 0;
      for (int i = 0; i < 5; i++) { sys += BP_SYS_COEF[i] * x[i]; dia += BP_DIA_COEF[i] * x[i]; }
    }
#endif

    // canh bao
    Reading r;
    r.ppgValid = accepted; r.hr = w.ppg.hr; r.spo2 = w.ppg.spo2;
    r.tempValid = tStable; r.temp = w.temp; r.tempBase = tempBase;
    r.gsrValid = !isnan(gsrRel) && w.motion <= MOTION_STD_MAX_G; r.gsrRel = gsrRel;
    r.bpValid = !isnan(sys); r.sys = sys; r.dia = dia;
    AlertType fired[AL_COUNT];
    const int nf = alerts.evaluate(r, now, fired, AL_COUNT);
    view.warning=alerts.warnings();
    if (alerts.buzz()) {
      const uint8_t pat=BEEP_ALERT;
      xQueueSend(buzQ,&pat,0);
      logmsg("# BUZZ alert mask=0x%02X\n",view.warning);
    }
    for (int i = 0; i < nf; i++) {
      char v[96];
      switch (fired[i]) {
        case AL_HR_LOW: case AL_HR_HIGH: snprintf(v, sizeof v, "%.0f nhịp/phút", r.hr); break;
        case AL_SPO2_LOW: snprintf(v, sizeof v, "%.0f %%", r.spo2); break;
        case AL_TEMP: snprintf(v, sizeof v, "%.2f °C (mức nền %.2f °C)", r.temp, r.tempBase); break;
        case AL_GSR: snprintf(v, sizeof v, "+%.0f %% so với mức nền", r.gsrRel); break;
        case AL_BP: snprintf(v, sizeof v, "~%.0f/%.0f mmHg (ước lượng từ PPG, thử nghiệm)", r.sys, r.dia); break;
        default: v[0] = 0;
      }
      raiseAlert(fired[i], v, w.ppg.sqi, now);
    }

    // trang thai cho OLED
    xSemaphoreTake(liveMx, portMAX_DELAY);
    live.view=view;
    live.okOled=okOled;
    live.sampleMs=now; live.sessionStart=boot;
    live.timeOk=netTimeOk();
    if (!(live.alert[0] && !strcmp(live.alert,"TE NGA") && now-live.alertMs<60000)) {
      live.alert[0]=0;
      for(int a=0;a<AL_FALL;++a) if (view.warning & (1u<<a)) {
        strlcpy(live.alert,alertShort((AlertType)a),sizeof live.alert); live.alertMs=now;
        break;
      }
    }
    live.ppg = w.ppg; live.temp = w.temp; live.tempBase = tempBase; live.tempStable = tStable;
    live.gsrMv = w.gsrMv; live.gsrRel = gsrRel; live.gsrContact = gsrContact; live.gsrBaseReady = !isnan(gsrBase);
    live.motion = w.motion; live.sys = sys; live.dia = dia;
    live.okMax = maxs.ok; live.okTemp = tsen.ok; live.okMpu = mpu.ok;
    xSemaphoreGive(liveMx);

    // gom 10 s thanh mot dong Google Sheets
    if (accepted) { if (nHr < 12) aHr[nHr++] = w.ppg.hr; if (!isnan(w.ppg.spo2) && nSp < 12) aSp[nSp++] = w.ppg.spo2; }
    if (tStable && nT < 12) aT[nT++] = w.temp;
    if (isfinite(w.gsrMv) && nG < 12) aG[nG++] = w.gsrMv;
    if (!isnan(gsrRel) && nGr < 12) aGr[nGr++] = gsrRel;
    if (!isnan(sys) && nS < 12) { aS[nS] = sys; aD[nS] = dia; nS++; }
    if (nQ < 12) aQ[nQ++] = w.ppg.sqi;
    flags |= w.ppg.reason;
    if (now - rowStart >= SHEET_ROW_MS) {
      SheetRow row;
      row.ms = now;
      netTimestamp(row.ts, sizeof row.ts);
      row.hr = medianOf(aHr, nHr); row.spo2 = medianOf(aSp, nSp); row.temp = medianOf(aT, nT);
      row.gsrMv = medianOf(aG, nG); row.gsrRel = medianOf(aGr, nGr);
      row.sys = medianOf(aS, nS); row.dia = medianOf(aD, nS); row.sqi = medianOf(aQ, nQ);
      row.flags = flags;
      netQueueRow(row);
      nHr = nSp = nT = nG = nGr = nS = nQ = 0; flags = 0; rowStart = now;
    }
  }
}

// ---------------- tac vu OLED ----------------
static void displayTask(void*) {
  uint32_t lastProbe = 0;
  for (;;) {
    Snapshot s;
    xSemaphoreTake(liveMx, portMAX_DELAY); s = live; xSemaphoreGive(liveMx);
    s.okOled = okOled;
    char clk[8]; netClock(clk, sizeof clk);
    if (xSemaphoreTake(i2cMx, pdMS_TO_TICKS(100)) == pdTRUE) {
      if (millis() - lastProbe >= 3000) {
        lastProbe = millis();
        if (!i2cPresent(ADDR_OLED)) okOled = false;
        else if (!okOled) okOled = displayBegin();
      }
      if (okOled) okOled = displayDraw(s, clk);
      xSemaphoreGive(i2cMx);
    }
    vTaskDelay(pdMS_TO_TICKS(s.alert[0] ? 240 : 400));
  }
}

// ---------------- tac vu buzzer ----------------
static void beep(int onMs, int offMs, int times, bool onlyWorn=false) {
  if (!BUZZER_ENABLED) return;
  for (int i = 0; i < times; i++) {
    if (onlyWorn && !measuring) return;
    digitalWrite(PIN_BUZZER, HIGH);
    for (int t=0;t<onMs && (!onlyWorn || measuring);t+=20) vTaskDelay(pdMS_TO_TICKS(20));
    digitalWrite(PIN_BUZZER, LOW);  vTaskDelay(pdMS_TO_TICKS(offMs));
  }
}
static void buzzerTask(void*) {
  uint8_t p;
  for (;;) {
    if (xQueueReceive(buzQ, &p, portMAX_DELAY) != pdTRUE) continue;
    if (p == BEEP_SHORT) beep(80, 50, 1);
    else if (p == BEEP_ALERT) beep(200, 150, 3, true);
    else if (p == BEEP_FALL) beep(600, 300, 10);     // te nga: bip du ca khi vong da tuot
    else beep(200,150,3);
  }
}

// ---------------- lenh Serial ----------------
static const char* resetName() {
  switch (esp_reset_reason()) {
    case ESP_RST_POWERON: return "cap nguon"; case ESP_RST_SW: return "lenh reset"; case ESP_RST_PANIC: return "LOI CHUONG TRINH";
    case ESP_RST_INT_WDT: case ESP_RST_TASK_WDT: case ESP_RST_WDT: return "WATCHDOG"; case ESP_RST_BROWNOUT: return "SUT AP (pin yeu)";
    case ESP_RST_DEEPSLEEP: return "thuc day"; case ESP_RST_EXT: return "chan EN"; default: return "khac";
  }
}

static void printStatus() {
  Snapshot s;
  xSemaphoreTake(liveMx, portMAX_DELAY); s = live; xSemaphoreGive(liveMx);
  const char* phases[]={"IDLE","MOTION","SETTLING","WEAK","LIVE","MEAN"};
  char clk[8]; netClock(clk,sizeof clk);
  const SessionView& v=s.view;
  logmsg("PHASE=%s TIME=%s stable=%u elapsed=%u showHR=%.1f showSp=%.1f nHR=%u nSp=%u warn=%u IR=%.0f\n",
    phases[(int)v.phase],clk[0]?clk:"--:--",v.stableSec,v.seconds,v.hr,v.sp,v.nHr,v.nSp,v.warning,s.ppg.dcIr);
  xSemaphoreTake(i2cMx, portMAX_DELAY);
  logmsg("OLED=%d MAX30102=%d MAX30205=%d@0x%02X MPU6050=%d ID=0x%02X\n",
         int(okOled), maxs.ok, tsen.ok, tsen.address, mpu.ok, mpu.whoAmI);
  xSemaphoreGive(i2cMx);
  logmsg("HR=%.1f SpO2=%.1f R=%.3f PI=%.2f AC=%.3f%% SQI=%.2f hople=%d ly_do=0x%02X DC_IR=%.0f LED IR %.1f mA\n",
       s.ppg.hr, s.ppg.spo2, s.ppg.R, s.ppg.pi, s.ppg.acPct, s.ppg.sqi, s.ppg.valid, s.ppg.reason, s.ppg.dcIr, maxs.irPa * 0.2f);
  logmsg("Da=%.2fC (nen %.2f, on dinh=%d)  GSR=%.0fmV (%.1f%%, tiep xuc=%d, co nen=%d)  chuyen dong=%.3fg\n",
       s.temp, s.tempBase, s.tempStable, s.gsrMv, s.gsrRel, s.gsrContact, s.gsrBaseReady, s.motion);
  char b[200]; netStatus(b, sizeof b); logmsg("%s\n", b);
  logmsg("He thong: chay %lus, heap trong %u B (khoi lon nhat %u B, thap nhat %u B), khoi dong do %s\n",
         (unsigned long)(millis() / 1000), (unsigned)ESP.getFreeHeap(), (unsigned)ESP.getMaxAllocHeap(),
         (unsigned)ESP.getMinFreeHeap(), resetName());
  printSettings();
}

// Doc truc tiep tung cam bien, ke ca khi chua deo: dung de kiem tra day noi.
static void printSensors() {
  float t = NAN, ax = NAN, ay = NAN, az = NAN;
  xSemaphoreTake(liveMx, portMAX_DELAY); const float irDc = live.ppg.dcIr; const bool worn = live.view.worn(); xSemaphoreGive(liveMx);
  xSemaphoreTake(i2cMx, portMAX_DELAY);
  const bool tOk = tsen.address && tsen.read(t);
  const bool aOk = mpu.ok && mpu.read(ax, ay, az);
  xSemaphoreGive(i2cMx);
  const float mv = readGsrMv(PIN_GSR);
  logmsg("SENS MAX30102: %s", maxs.ok ? "" : "LOI");
  if (maxs.ok) logmsg("IR=%.0f (%s; >= %.0f la co tiep xuc), LED do %.1f mA%s, IR %.1f mA", irDc, worn ? "dang deo" : "chua deo",
                      PPG_CONTACT_DC_MIN, maxs.redPa * 0.2f, maxs.redOn ? "" : " (tat)", maxs.irPa * 0.2f);
  logmsg("\nSENS MAX30205: %s", tOk ? "" : "LOI");
  if (tOk) logmsg("%.2f C", t);
  logmsg("\nSENS MPU6050: %s", aOk ? "" : "LOI");
  if (aOk) logmsg("ax=%.2f ay=%.2f az=%.2f |a|=%.2f g", ax, ay, az, sqrtf(ax*ax+ay*ay+az*az));
  logmsg("\nSENS GSR GPIO%d: %.0f mV (%s)\n", PIN_GSR, mv,
         mv < 20 ? "gan 0 V: kiem tra day SIG/VCC" : mv >= GSR_OPEN_MV ? "ho mach/chua cham da" : "co tiep xuc");
}

static void handleCommand(String& line) {
  if (line.startsWith("WIFISET ")) {
    const int split=line.indexOf('\t',8);
    bool queued=false;
    if (split>8) {
      line.setCharAt(split,0);
      queued=netWiFiSetup(line.c_str()+8,line.c_str()+split+1);
    }
    for (size_t i=0;i<line.length();i++) line.setCharAt(i,0);
    Serial.println(queued ? "WIFISET OK" : "WIFISET INVALID");
    return;
  }
  line.trim();
  String up = line; up.toUpperCase();
  if (up == "HELP" || up == "?") {
    logmsg("Lenh: STATUS | SENS (doc tung cam bien) | NET (thu ket noi Internet) | SCAN | OLED | WIFI? | WEB | TIME <Unix UTC> | RAW | FEAT | STOP\n"
         "      BASE (lay lai muc nen GSR) | BUZ | TG (thu Telegram) | SET <khoa> <gia tri> | GET | RESET\n"
         "      khoa: hrlo hrhi spo2lo tdelta gsrrel bpsys bpdia nwin localwin coolmin fallsens(0 thap,1 vua,2 cao,3 toi da)\n");
  } else if (up=="WIFI?") netWiFiStatus();
  else if (up=="WEB") dashboardInfo();
  else if (up.startsWith("TIME ")) {
    char* end=nullptr;
    const int64_t sec=strtoll(line.c_str()+5,&end,10);
    if (*end || sec<1700000000LL || sec>4102444800LL) { logmsg("# TIME invalid\n"); return; }
    timeval now={}; now.tv_sec=(time_t)sec;
    if (settimeofday(&now,nullptr)!=0) { logmsg("# TIME failed\n"); return; }
    char stamp[24]; netTimestamp(stamp,sizeof stamp);
    logmsg("# SYNC %s\n",stamp);
  } else if (up == "STATUS") printStatus();
  else if (up == "SENS") printSensors();
  else if (up == "NET") { logmsg("# Dang thu ket noi Google va Telegram (toi da ~45 s)...\n"); netRequestTest(); }
  else if (up == "RESET") { logmsg("# Khoi dong lai...\n"); delay(100); ESP.restart(); }
  else if (up == "SCAN") scanBus();
  else if (up == "OLED" && !rawMode) {
    static uint8_t frame[1024];
    xSemaphoreTake(i2cMx, portMAX_DELAY);
    const bool ready = okOled;
    if (ready) displayCopy(frame);
    xSemaphoreGive(i2cMx);
    if (!ready) { logmsg("OLED OFFLINE\n"); return; }
    const char* digits = "0123456789ABCDEF";
    for (int page=0;page<8;++page) {
      char row[257];
      for (int x=0;x<128;++x) {
        const uint8_t v=frame[page*128+x];
        row[2*x]=digits[v>>4]; row[2*x+1]=digits[v&15];
      }
      row[256]=0;
      Serial.printf("OLED%d=%s\n",page,row);
    }
  }
  else if (up == "RAW") { Serial.println("# RAW: t_ms,red,ir - go STOP de dung"); rawMode = true; }
  else if (up == "FEAT") { featMode = true; logmsg("# FEAT: F,t_ms,hr,tUp,pw50,ri,sqi,hople\n"); }
  else if (up == "STOP") { rawMode = false; featMode = false; logmsg("# Da dung\n"); }
  else if (up == "BASE") rebaseGsr = true;
  else if (up == "BUZ") {
    if (!BUZZER_ENABLED) logmsg("# Khong co buzzer (BUZZER_ENABLED 0 trong config.h)\n");
    else { const uint8_t p = BEEP_MANUAL; xQueueSend(buzQ, &p, 0); }
  }
  else if (up == "TG") { char ts[24]; netTimestamp(ts, sizeof ts); char m[120]; snprintf(m, sizeof m, "Tin thử từ %s lúc %s", DEVICE_ID, ts);
                         logmsg(netQueueTelegram(m) ? "# Da xep tin thu vao hang doi\n" : "# Chua dien BOT_TOKEN trong secrets.h\n"); }
  else if (up == "GET") printSettings();
  else if (up.startsWith("SET ")) {
    const int sp = line.indexOf(' ', 4);
    if (sp < 0) { logmsg("Cu phap: SET <khoa> <gia tri>\n"); return; }
    String key = line.substring(4, sp); key.toLowerCase();
    const String val = line.substring(sp + 1);
    char* end = nullptr; const float v = strtof(val.c_str(), &end);
    if (end == val.c_str() || !isfinite(v)) { logmsg("Gia tri khong hop le\n"); return; }
    if (setSetting(key, v)) printSettings(); else logmsg("Khoa '%s' khong co hoac gia tri ngoai pham vi\n", key.c_str());
  } else if (line.length()) logmsg("Lenh khong hop le. Go HELP.\n");
}

// ---------------- setup / loop ----------------
void setup() {
  Serial.begin(115200);
  delay(300);
  if (BUZZER_ENABLED) { pinMode(PIN_BUZZER, OUTPUT); digitalWrite(PIN_BUZZER, LOW); }
  pinMode(PIN_MPU_INT, INPUT);
  analogReadResolution(12);
  logmsg("\n=== Vong deo ESP32 - %s === (khoi dong do: %s)\n", DEVICE_ID, resetName());

  liveMx = xSemaphoreCreateMutex(); i2cMx = xSemaphoreCreateMutex();
  winQ = xQueueCreate(4, sizeof(WinMsg)); fallQ = xQueueCreate(4, sizeof(FallMsg)); buzQ = xQueueCreate(4, sizeof(uint8_t));

  Wire.begin(PIN_I2C_SDA, PIN_I2C_SCL, I2C_FREQ_HZ);
  delay(100);
  for (int attempt=0;attempt<4;++attempt) {
    if (!okOled) okOled = i2cPresent(ADDR_OLED) && displayBegin();
    initSensors(false);
    if (okOled && maxs.ok && tsen.ok && mpu.ok) break;
    delay(60);
  }
  if (okOled) okOled = displayBoot(maxs.ok,tsen.ok,mpu.ok);
  initSensors(true);

  PpgParams pp;
  pp.fs = PPG_FS; pp.winSec = PPG_WIN_SEC; pp.contactDcMin = PPG_CONTACT_DC_MIN;
  pp.piMin = PPG_PI_MIN; pp.rrCvMax = PPG_RRCV_MAX; pp.motionStdMax = MOTION_STD_MAX_G;
  ppg.begin(pp);
  loadSettings();
  fall.begin(FallParams::preset(fallLevel)); fallLevelApplied = fallLevel;
  printSettings();

  xTaskCreatePinnedToCore(sensorTask, "sensor", 8192, nullptr, 3, nullptr, 1);
  xTaskCreatePinnedToCore(logicTask, "logic", 8192, nullptr, 2, nullptr, 1);
  xTaskCreatePinnedToCore(buzzerTask, "buzzer", 2048, nullptr, 1, nullptr, 0);
  delay(1500);                                  // de doc ket qua kiem tra tren OLED
  xTaskCreatePinnedToCore(displayTask, "display", 4096, nullptr, 1, nullptr, 0);
  netStart();
  const uint8_t p = BEEP_SHORT; xQueueSend(buzQ, &p, 0);
  logmsg("San sang. Go HELP de xem lenh.\n");
}

void loop() {
  dashboardTick();
  static String line;
  static bool overflow=false;
  while (Serial.available()) {
    const char c = Serial.read();
    if (c == '\n' || c == '\r') {
      if (line.length() && !overflow) handleCommand(line);
      line = ""; overflow=false;
    } else if (line.length()<128) line+=c;
    else overflow=true;
  }
  delay(20);
}
