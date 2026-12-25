#pragma once
#include <stdint.h>
void dashboardTick();
void dashboardInfo();         // serial over USB
uint32_t pairingCode();       // zero when no request is pending
void scopePush(uint32_t ir);
void scopeReset();
void dashboardSuspend();      // tat tam may chu web truoc khi mo ket noi TLS
void dashboardResume();
