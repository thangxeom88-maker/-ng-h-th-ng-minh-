// drivers.h - Driver muc thanh ghi cho MAX30102, MAX30205, MPU6050 va doc GSR
#pragma once
#include <Arduino.h>

bool i2cPresent(uint8_t addr);
bool i2cWrite8(uint8_t addr, uint8_t reg, uint8_t val);
bool i2cRead(uint8_t addr, uint8_t reg, uint8_t* buf, size_t n);
uint8_t i2cRead8(uint8_t addr, uint8_t reg);

class Max30102 {
 public:
  bool ok = false;
  bool begin();
  bool redEnabled(bool enabled);
  bool setLeds(uint8_t red, uint8_t ir);         // dong LED (0,2 mA / don vi); red ap dung khi LED do dang bat
  uint8_t redPa = 0, irPa = 0;                   // dong dang dat
  bool redOn = false;
  // doc toan bo mau dang cho trong FIFO; tra ve so mau (toi da maxN)
  int readFifo(uint32_t* red, uint32_t* ir, int maxN);
};

class Max30205 {
 public:
  bool ok = false;
  uint8_t address = 0;
  bool begin();
  bool read(float& celsius);
};

class Mpu6050 {
 public:
  bool ok = false;
  uint8_t whoAmI = 0;
  bool begin();
  bool read(float& ax, float& ay, float& az);   // don vi g
};

float readGsrMv(int pin, int samples = 32);
