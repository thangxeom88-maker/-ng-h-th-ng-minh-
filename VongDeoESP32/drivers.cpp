// drivers.cpp - xem drivers.h. Goi cac ham I2C khi dang giu i2cMx.
#include "drivers.h"
#include <Wire.h>
#include "config.h"

bool i2cPresent(uint8_t addr) {
  Wire.beginTransmission(addr);
  return Wire.endTransmission() == 0;
}

bool i2cWrite8(uint8_t addr, uint8_t reg, uint8_t val) {
  Wire.beginTransmission(addr);
  Wire.write(reg);
  Wire.write(val);
  return Wire.endTransmission() == 0;
}

bool i2cRead(uint8_t addr, uint8_t reg, uint8_t* buf, size_t n) {
  Wire.beginTransmission(addr);
  Wire.write(reg);
  if (Wire.endTransmission(false) != 0) return false;
  if (Wire.requestFrom((int)addr, (int)n) != (int)n) return false;
  for (size_t i = 0; i < n; i++) buf[i] = Wire.read();
  return true;
}

uint8_t i2cRead8(uint8_t addr, uint8_t reg) {
  uint8_t v = 0;
  i2cRead(addr, reg, &v, 1);
  return v;
}

// ---------------- MAX30102 ----------------
enum {
  MX_INT1 = 0x00, MX_INT2 = 0x01, MX_FIFO_WR = 0x04, MX_OVF = 0x05, MX_FIFO_RD = 0x06, MX_FIFO_DATA = 0x07,
  MX_FIFO_CFG = 0x08, MX_MODE = 0x09, MX_SPO2_CFG = 0x0A, MX_LED1 = 0x0C, MX_LED2 = 0x0D, MX_PART_ID = 0xFF
};

bool Max30102::begin() {
  ok = false;
  if (!i2cPresent(ADDR_MAX30102)) return false;
  if (i2cRead8(ADDR_MAX30102, MX_PART_ID) != 0x15) return false;
  i2cWrite8(ADDR_MAX30102, MX_MODE, 0x40);                       // reset
  for (int i = 0; i < 20 && (i2cRead8(ADDR_MAX30102, MX_MODE) & 0x40); i++) delay(5);
  i2cRead8(ADDR_MAX30102, MX_INT1); i2cRead8(ADDR_MAX30102, MX_INT2);
  i2cWrite8(ADDR_MAX30102, MX_FIFO_CFG, (0b010 << 5) | (1 << 4) | 0x0F);  // TB 4 mau, cho phep ghi de
  i2cWrite8(ADDR_MAX30102, MX_SPO2_CFG, (0b01 << 5) | (0b011 << 2) | 0b11); // 4096 nA, 400 mau/s, 411 us (18 bit)
  i2cWrite8(ADDR_MAX30102, MX_LED1, 0);  // chi dung IR khi cho deo
  i2cWrite8(ADDR_MAX30102, MX_LED2, MAX_LED_IR_PA);
  redPa = MAX_LED_RED_PA; irPa = MAX_LED_IR_PA; redOn = false;
  i2cWrite8(ADDR_MAX30102, MX_FIFO_WR, 0);
  i2cWrite8(ADDR_MAX30102, MX_OVF, 0);
  i2cWrite8(ADDR_MAX30102, MX_FIFO_RD, 0);
  ok = i2cWrite8(ADDR_MAX30102, MX_MODE, 0x03);                  // che do SpO2: do + hong ngoai
  return ok;
}

bool Max30102::redEnabled(bool enabled) {
  // Bat: dong mac dinh. Tat: tra ca LED hong ngoai ve muc mac dinh de viec nhan biet deo luon nhu nhau.
  redPa = MAX_LED_RED_PA; redOn = enabled;
  if (!enabled && irPa != MAX_LED_IR_PA) {
    irPa = MAX_LED_IR_PA;
    i2cWrite8(ADDR_MAX30102, MX_LED2, irPa);
  }
  for (int i=0;i<3;i++) if (i2cWrite8(ADDR_MAX30102, MX_LED1, enabled ? redPa : 0)) return true;
  ok=false;
  return false;
}

bool Max30102::setLeds(uint8_t red, uint8_t ir) {
  redPa = red; irPa = ir;
  const bool a = i2cWrite8(ADDR_MAX30102, MX_LED1, redOn ? red : 0);
  const bool b = i2cWrite8(ADDR_MAX30102, MX_LED2, ir);
  if (!a || !b) ok = false;
  return a && b;
}

int Max30102::readFifo(uint32_t* red, uint32_t* ir, int maxN) {
  uint8_t fifo[3];
  if (!i2cRead(ADDR_MAX30102, MX_FIFO_WR, fifo, 3)) return 0;
  const uint8_t wr = fifo[0] & 0x1F;
  const uint8_t rd = fifo[2] & 0x1F;
  int n = (wr - rd) & 0x1F;
  if (n == 0 && fifo[1] > 0) n = 32;     // FIFO day
  if (n > maxN) n = maxN;
  int got = 0;
  uint8_t b[126];
  while (got < n) {
    const int chunk = (n - got) > 21 ? 21 : (n - got);           // bo dem Wire 128 byte
    if (!i2cRead(ADDR_MAX30102, MX_FIFO_DATA, b, chunk * 6)) break;
    for (int i = 0; i < chunk; i++) {
      const uint8_t* p = b + i * 6;
      uint32_t s1 = (((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | p[2]) & 0x3FFFF;
      uint32_t s2 = (((uint32_t)p[3] << 16) | ((uint32_t)p[4] << 8) | p[5]) & 0x3FFFF;
#if MAX_SWAP_RED_IR
      red[got + i] = s2; ir[got + i] = s1;
#else
      red[got + i] = s1; ir[got + i] = s2;
#endif
    }
    got += chunk;
  }
  return got;
}

// ---------------- MAX30205 ----------------
bool Max30205::begin() {
  ok = false;
  address = 0;
  const uint8_t choices[] = {ADDR_MAX30205, ADDR_TEMP_ALT};
  for (uint8_t a : choices) {
    if (!i2cPresent(a)) continue;
    // Read the repeated configuration byte and verify reset thresholds
    // before accepting the alternate address on the shared bus.
    uint8_t cfg[2], low[2], high[2];
    if (!i2cRead(a, 1, cfg, 2) || cfg[0] != cfg[1]) continue;
    if (a == ADDR_TEMP_ALT &&
        (!i2cRead(a, 2, low, 2) || !i2cRead(a, 3, high, 2) ||
         low[0] != 0x4b || low[1] || high[0] != 0x50 || high[1])) continue;
    if ((cfg[0] & 0x21) && !i2cWrite8(a, 1, 0)) continue;
    address = a;
    ok = true;
    return true;
  }
  return false;
}

bool Max30205::read(float& celsius) {
  uint8_t b[2];
  if (!address || !i2cRead(address, 0x00, b, 2)) {
    ok = false;
    return false;
  }
  const int16_t raw = (int16_t)(((uint16_t)b[0] << 8) | b[1]);
  celsius = raw * 0.00390625f;
  return true;
}

// ---------------- MPU6050 ----------------
bool Mpu6050::begin() {
  ok = false;
  if (!i2cPresent(ADDR_MPU6050)) return false;
  whoAmI = i2cRead8(ADDR_MPU6050, 0x75);       // 0x68 la ban goc; module nhai co the tra 0x70, 0x72, 0x98
  i2cWrite8(ADDR_MPU6050, 0x6B, 0x01);          // danh thuc, xung nhip theo gyro X
  delay(10);
  i2cWrite8(ADDR_MPU6050, 0x1A, 0x03);          // loc thong thap ~44 Hz
  i2cWrite8(ADDR_MPU6050, 0x1B, 0x08);          // gyro +-500 do/s
  ok = i2cWrite8(ADDR_MPU6050, 0x1C, 0x10);     // gia toc +-8 g (4096 LSB/g)
  return ok;
}

bool Mpu6050::read(float& ax, float& ay, float& az) {
  uint8_t b[6];
  if (!i2cRead(ADDR_MPU6050, 0x3B, b, 6)) return false;
  ax = (int16_t)((b[0] << 8) | b[1]) / 4096.0f;
  ay = (int16_t)((b[2] << 8) | b[3]) / 4096.0f;
  az = (int16_t)((b[4] << 8) | b[5]) / 4096.0f;
  return true;
}

// ---------------- GSR ----------------
float readGsrMv(int pin, int samples) {
  uint32_t s = 0;
  for (int i = 0; i < samples; i++) s += analogReadMilliVolts(pin);  // da hieu chinh theo eFuse cua ESP32
  return (float)s / samples;
}
