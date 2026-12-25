// state.h - Trang thai dung chung giua cac tac vu
#pragma once
#include <Arduino.h>
#include "ppg.h"
#include "session.h"

struct Snapshot {
  uint32_t sampleMs=0, sessionStart=0;
  SessionView view;
  PpgResult ppg;
  float temp = NAN, tempBase = NAN; bool tempStable = false;
  float gsrMv = NAN, gsrRel = NAN; bool gsrContact = false, gsrBaseReady = false;
  float motion = 0;
  float sys = NAN, dia = NAN;
  bool okOled = false, okMax = false, okTemp = false, okMpu = false;
  bool wifi = false, timeOk = false;
  char alert[40] = "";
  uint32_t alertMs = 0;
};

extern Snapshot live;
extern SemaphoreHandle_t liveMx;   // bao ve 'live'
extern SemaphoreHandle_t i2cMx;    // bao ve bus I2C dung chung
extern volatile bool rawMode;      // dang in PPG tho ra Serial

void logmsg(const char* fmt, ...) __attribute__((format(printf, 1, 2)));   // in log (tu tat khi dang in PPG tho)
