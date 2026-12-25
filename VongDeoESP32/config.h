// config.h - Cau hinh phan cung va thong so mac dinh
// Theo SO DO NOI DAY CHINH THUC: ESP32 DevKit, MAX30102, CJMCU-30205, MPU6050, Grove GSR,
// OLED 1,3" I2C, nguon PowerBoost 1000C (buzzer qua S8050 la tuy chon).
#pragma once

// ---------------- Chan ESP32 ----------------
#define PIN_I2C_SDA   22
#define PIN_I2C_SCL   21
#define PIN_GSR       34      // ADC1_CH6 (khong dung chan ADC2 vi xung dot Wi-Fi)
#define DASHBOARD_ENABLED 1   // 1 = trang web xem truc tiep http://<IP tren OLED> (ton RAM, lam phan manh bo nho TLS)
#define SHEETS_ENABLED    1   // 1 = gui du lieu len Google Sheets (trang web tu tam tat vai giay moi lan gui de du RAM cho TLS)
#define BUZZER_ENABLED 0      // 0 = khong lap buzzer (canh bao chi tren OLED, Telegram, Sheets); 1 = co buzzer
#define PIN_BUZZER    25      // -> R 1 kOhm -> chan B cua S8050; muc cao = keu
#define PIN_MPU_INT   27      // MPU6050 INT: da noi nhung ban nay doc theo chu ky, chua dung ngat
#define I2C_FREQ_HZ   100000

// ---------------- Dia chi I2C ----------------
#define ADDR_OLED      0x3C
#define ADDR_MAX30102  0x57
#define ADDR_MAX30205  0x48   // A0, A1, A2 noi GND
#define ADDR_TEMP_ALT  0x4C   // A2 cao, A0 va A1 thap
#define ADDR_MPU6050   0x68   // AD0 noi GND

// OLED: 1 = driver SH1106 (hay gap o loai 1,3"), 0 = SSD1306. Hien thi lech/rac thi doi so nay.
#define OLED_SH1106    1

#define DEVICE_ID      "vong01"
#define TZ_OFFSET_SEC  (7 * 3600)   // gio Viet Nam

// ---------------- MAX30102 ----------------
#define PPG_FS             100      // 400 mau/s, trung binh 4 -> 100 mau/s
#define PPG_WIN_SEC        4
#define MAX_LED_RED_PA     0x24     // ~7,2 mA (0,2 mA moi don vi)
#define MAX_LED_IR_PA      0x24
#define MAX_SWAP_RED_IR    0        // 1 neu module cua ban dao kenh do/hong ngoai (SpO2 ra vo ly)
#define LED_AUTO           1        // tu chinh dong LED trong ~1 s dau sau khi deo
#define LED_TARGET_DC      140000.0f// muc DC mong muon (~53 % thang 18 bit)
#define LED_PA_MIN         0x10     // 3,2 mA
#define LED_PA_MAX         0x7F     // 25,4 mA (gioi han de tiet kiem pin)
#define PPG_CONTACT_DC_MIN 50000.0f // muc DC hong ngoai toi thieu khi ap len da
#define PPG_PI_MIN         0.05f    // chi so tuoi mau toi thieu (%)
#define PPG_RRCV_MAX       0.15f
#define FLAT_AC_PCT        0.008f   // IR dao dong duoi muc nay (RMS, % DC) trong 15 s = vat vo tri, ngung do
#define MOTION_STD_MAX_G   0.08f    // lon hon = dang cu dong, bo cua so do

// ---------------- Nhiet do, GSR ----------------
#define TEMP_SETTLE_MS     (180UL * 1000)  // cho MAX30205 on dinh nhiet sau khi deo
#define GSR_BASE_MS        (60UL * 1000)   // lay muc nen GSR trong 60 s dau (deo yen)
#define GSR_OPEN_MV        3000.0f         // tren muc nay coi nhu chua tiep xuc dien cuc
#define GSR_REL_SIGN       1.0f            // 1: dien ap GSR giam khi dien dan da tang. Thu nam chat dien cuc:
                                           //    neu "GSR %" tang len la dung, neu giam thi doi thanh -1.0f

// ---------------- Uoc luong huyet ap (thu nghiem) ----------------
// Chi bat sau khi da hieu chuan bang tools/fit_bp.py. Thu tu: hang so, tUp(s), pw50(s), HR, RI
#define BP_MODEL_ENABLED   0
static const float BP_SYS_COEF[5] = {0, 0, 0, 0, 0};
static const float BP_DIA_COEF[5] = {0, 0, 0, 0, 0};

// ---------------- Luu Google Sheets ----------------
#define SHEET_ROW_MS       (10UL * 1000)   // moi 10 s mot dong
#define SHEET_SEND_MS      (60UL * 1000)   // gui theo lo moi 60 s
#define SHEET_BATCH_MAX    30
#if SHEETS_ENABLED
#define SHEET_BUFFER_ROWS  180             // ~30 phut du lieu khi mat mang (giu RAM cho TLS)
#else
#define SHEET_BUFFER_ROWS  1               // Sheets tat: khong giu bo dem
#endif
