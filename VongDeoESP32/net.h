// net.h - Wi-Fi, gio NTP, Telegram, Google Sheets (chay trong tac vu rieng)
#pragma once
#include <Arduino.h>

struct SheetRow {
  uint32_t ms = 0;                                // millis() luc tao dong (de sua gio neu luc do chua co NTP)
  uint32_t seq = 0;                               // so thu tu, net.cpp tu gan; dung chong ghi trung
  char ts[24];
  float hr, spo2, temp, gsrMv, gsrRel, sys, dia, sqi;
  uint16_t flags;
};

void netStart();                                  // tao tac vu mang (nhan 0)
void netWiFiStatus();
bool netWiFiSetup(const char* ssid, const char* pass);
bool netConfigured();                             // da dien secrets.h chua
bool netWifiUp();
bool netTimeOk();
void netTimestamp(char* buf, size_t n);           // "2026-12-23 10:30:05" hoac "t+123s"
void netClock(char* buf, size_t n);               // "10:30" hoac ""
bool netQueueTelegram(const char* text);
void netQueueRow(const SheetRow& r);
void netStatus(char* buf, size_t n);              // tom tat cho lenh STATUS
void netRequestTest();                            // lenh NET: thu ket noi TLS toi Google va Telegram

bool setBot(const char*,const char*);
bool botEnabled();
