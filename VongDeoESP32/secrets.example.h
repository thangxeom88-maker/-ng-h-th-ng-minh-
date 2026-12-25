// secrets.example.h - MAU thong tin bi mat.
// Sao chep file nay thanh "secrets.h" (cung thu muc) roi dien thong tin cua ban.
// secrets.h da nam trong .gitignore: KHONG dua len GitHub.
#pragma once

// Wi-Fi 2,4 GHz (ESP32 khong ho tro 5 GHz)
#define WIFI_SSID   "TEN_WIFI"
#define WIFI_PASS   "MAT_KHAU_WIFI"

// Telegram: tao bot qua @BotFather de lay token; chat ID cua nguoi nhan canh bao
#define BOT_TOKEN   "123456789:ABC-DEF_thay_bang_token_cua_ban"
#define CHAT_ID     ""

// Google Sheets: dia chi ".../exec" khi trien khai Apps Script (google_apps_script/Code.gs)
#define WEBAPP_URL  "https://script.google.com/macros/s/MA_TRIEN_KHAI/exec"
// Phai trung voi Script Property SHEET_KEY. Nen dung chuoi dai, ngau nhien.
#define SHEET_KEY   "doi_thanh_chuoi_bi_mat_dai"
