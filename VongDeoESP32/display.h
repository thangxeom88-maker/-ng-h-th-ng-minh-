// display.h - Man hinh OLED 1,3" (U8g2)
#pragma once
#include "state.h"

bool displayBegin();                                   // goi khi dang giu i2cMx
bool displayBoot(bool pulse, bool temp, bool motion);
bool displayDraw(const Snapshot& s, const char* clock);
void displayCopy(uint8_t* dst);
