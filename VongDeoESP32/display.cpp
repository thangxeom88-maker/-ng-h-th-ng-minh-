// 128 x 64 OLED. One bitmap row per integer, most significant pixel on the left.
#include "display.h"
#include "config.h"
#include <U8g2lib.h>
#include <Wire.h>
#include <WiFi.h>
#include <time.h>
#include "logic.h"
#include "net.h"
#include "dashboard.h"

#if OLED_SH1106
static U8G2_SH1106_128X64_NONAME_F_HW_I2C ui(U8G2_R0, U8X8_PIN_NONE, PIN_I2C_SCL, PIN_I2C_SDA);
#else
static U8G2_SSD1306_128X64_NONAME_F_HW_I2C ui(U8G2_R0, U8X8_PIN_NONE, PIN_I2C_SCL, PIN_I2C_SDA);
#endif
static uint8_t sent[1024];
static bool forceFull = true;

static bool packet(uint8_t kind, const uint8_t* data, size_t len) {
  Wire.beginTransmission(ADDR_OLED);
  Wire.write(kind);
  Wire.write(data, len);
  return Wire.endTransmission() == 0;
}

// Redraw only modified columns. Repeat the column and page command on a retry.
static bool flushPanel() {
  uint8_t* frame = ui.getBufferPtr();
  for (int page = 0; page < 8; ++page) {
    int offset = 128 * page, left = 0, right = 127;
    if (!forceFull) {
      while (left < 128 && frame[offset+left] == sent[offset+left]) ++left;
      if (left == 128) continue;
      while (right > left && frame[offset+right] == sent[offset+right]) --right;
    }
    while (left <= right) {
      int n = right - left + 1;
      if (n > 64) n = 64;
      const int col = left + (OLED_SH1106 ? 2 : 0);
      const uint8_t cmd[] = {uint8_t(0xb0 + page), uint8_t(col & 15), uint8_t(0x10 | (col >> 4))};
      bool success = false;
      for (int attempt=0; attempt<3 && !success; ++attempt) {
        if (attempt) delay(2);
        success = packet(0, cmd, sizeof(cmd)) && packet(0x40, frame+offset+left, n);
      }
      if (!success) { forceFull = true; return false; }
      memcpy(sent + offset + left, frame + offset + left, n);
      left += n;
    }
  }
  forceFull = false;
  return true;
}

void displayCopy(uint8_t* dst) { memcpy(dst, sent, sizeof(sent)); }

bool displayBegin() {
  ui.setI2CAddress(ADDR_OLED << 1);
  ui.setBusClock(I2C_FREQ_HZ);
  // Use the same charge pump and page mode as the verified panel test.
  const uint8_t init[] = {0xae,0xd5,0x80,0xa8,0x3f,0xd3,0x00,0x40,
#if OLED_SH1106
    0xad,0x8b,
#endif
    0x8d,0x14,0x20,0x02,0xa1,0xc8,0xda,0x12,0x81,0x68,0xd9,0x22,0xdb,0x40,0xa4,0xa6};
  forceFull = true;
  if (!packet(0, init, sizeof(init))) return false;
  ui.clearBuffer();
  ui.setFontMode(1);
  ui.setDrawColor(1);
  const uint8_t on = 0xaf;
  return packet(0, &on, 1);
}

template<size_t N>
static void glyph(int x, int y, int w, const uint16_t (&rows)[N]) {
  for (size_t j=0; j<N; ++j)
    for (int i=0; i<w; ++i)
      if (rows[j] & (1u << (w-1-i))) ui.drawPixel(x+i,y+j);
}

static const uint16_t heart[] = {
  0b0011110000111100,0b0111111001111110,0b1111111111111111,
  0b1111110111111111,0b1111101011111111,0b1111101011011111,
  0b1000011100100001,0b0111111101111110,0b0011111111111100,
  0b0001111111111000,0b0000111111110000,0b0000011111100000,
  0b0000001111000000,0b0000000110000000
};
static const uint16_t drop[] = {
  0b000001100000,0b000001100000,0b000011110000,0b000111111000,
  0b000111111000,0b001111111100,0b011111111110,0b011011111110,
  0b110011111111,0b110011111111,0b011001111110,0b011111111110,
  0b001111111100,0b000011110000
};
static const uint16_t thermometer[] = {
  0x038,0x044,0x044,0x047,0x054,0x054,0x057,0x054,
  0x054,0x092,0x139,0x17d,0x17d,0x139,0x082,0x07c
};
static const uint16_t bolt[] = {
  0b0000001100,0b0000011100,0b0000111000,0b0001111000,0b0011110000,
  0b0111110000,0b1111111111,0b0000111110,0b0000111100,0b0001111000,
  0b0001110000,0b0011100000,0b0011000000,0b0010000000
};
static const uint16_t wifi[] = {0x1f0,0x60c,0x802,0x1f0,0x208,0x000,0xe0,0x40};
static const uint16_t trace[] = {
  0b00000100000000,0b00000100000000,0b00001010000000,0b00001010001000,
  0b11110010010111,0b00000010100000,0b00000001000000,0b00000001000000
};

static void center(int x,int y,const char* s) {
  ui.drawStr(x-int(ui.getStrWidth(s))/2, y, s);
}

// The compact font has a 6-pixel advance. Add the Vietnamese accents in
// the three free scanlines above / below the 7-pixel capital letters.
static void title(const char* text) {
  ui.setFont(u8g2_font_6x10_tr);
  int x = 52 - int(strlen(text))*3;
  ui.drawStr(x,11,text);
  auto acute = [x](int i) { ui.drawLine(x+i*6+2,2,x+i*6+3,1); };
  auto hat = [x](int i) { ui.drawPixel(x+i*6+1,2);ui.drawPixel(x+i*6+2,1);ui.drawPixel(x+i*6+3,2); };
  auto dot = [x](int i) {ui.drawPixel(x+i*6+2,12);};
  if (!strncmp(text,"D",1)) ui.drawHLine(x-1,7,4);
  if (!strcmp(text,"DAT NGON TAY")) {
    ui.drawPixel(x+7,1);ui.drawPixel(x+8,2);ui.drawPixel(x+9,1);dot(1);acute(6);
  } else if (!strcmp(text,"GIU TAY YEN")) {
    hat(9);
    ui.drawLine(x+16,4,x+17,3);ui.drawPixel(x+17,2);
    ui.drawLine(x+12,2,x+13,1);ui.drawLine(x+14,2,x+15,1);
  } else if (!strncmp(text,"DANG DO",7)) {
    ui.drawHLine(x+29,7,4);
  } else if (!strcmp(text,"CHO DEO")) {
    ui.drawHLine(x+23,7,4);
    ui.drawLine(x+16,4,x+17,3);ui.drawPixel(x+17,2);
    ui.drawLine(x+13,1,x+14,2);
  } else if (!strcmp(text,"TRUNG BINH")) {
    ui.drawLine(x+43,1,x+44,2);
  } else if (!strncmp(text,"ON DINH",7)) {
    hat(0);ui.drawPixel(x+4,1);ui.drawPixel(x+5,2);
    ui.drawHLine(x+17,7,4);dot(4);
  } else if (!strcmp(text,"TIN HIEU YEU")) {
    acute(1);hat(6);dot(6);hat(10);ui.drawLine(x+64,2,x+65,1);
  } else if (!strcmp(text,"LOI CAM BIEN")) {
    hat(1);ui.drawLine(x+10,2,x+11,1);hat(10);ui.drawLine(x+64,2,x+65,1);
    ui.drawHLine(x+31,1,2);ui.drawPixel(x+33,2);
  }
}
static void idleScreen(const Snapshot& s) {
  const bool synced=s.timeOk;
  time_t epoch=time(nullptr)+TZ_OFFSET_SEC;
  struct tm tmv={};
  if(synced) gmtime_r(&epoch,&tmv);
  char stamp[12]="--/--";
  if(synced) strftime(stamp,sizeof stamp,"%d/%m",&tmv);
  ui.drawRBox(0,0,86,14,5);
  ui.setDrawColor(0);
  // Hourglass and falling grain
  ui.drawHLine(6,2,10); ui.drawHLine(6,11,10);
  ui.drawLine(7,3,14,10); ui.drawLine(14,3,7,10);
  ui.drawHLine(9,4,4); ui.drawHLine(9,10,4);
  ui.drawPixel(10,7+(millis()/500)%3);
  title(!s.okMax ? "LOI CAM BIEN" : synced ? "CHO DEO" :
        s.wifi ? "DONG BO GIO" : netConfigured() ? "CHO WI-FI" : "CAI WI-FI");
  ui.setDrawColor(1);
  ui.setFont(u8g2_font_6x10_tr);
  center(109,11,stamp);
  ui.setFont(u8g2_font_logisoso30_tn);
  char hh[4]="--",mm[4]="--",ss[4]="--";
  if(synced) {
    strftime(hh,sizeof hh,"%H",&tmv); strftime(mm,sizeof mm,"%M",&tmv);
    strftime(ss,sizeof ss,"%S",&tmv);
  }
  center(27,50,hh); center(77,50,mm);
  ui.drawDisc(52,28,2); ui.drawDisc(52,42,2);
  ui.setFont(u8g2_font_helvB10_tr);
  center(112,50,ss);
  if(s.wifi) {
    glyph(107,22,12,wifi);
    ui.drawLine(110,32,112,34);
    ui.drawLine(112,34,116,30);
  } else {
    glyph(104,20,16,heart);
  }
  const String ip = s.wifi ? WiFi.localIP().toString() : String();
  if (DASHBOARD_ENABLED && s.wifi && ip != "0.0.0.0") {
    // dia chi trang web: go vao trinh duyet o dien thoai/may tinh cung mang Wi-Fi
    ui.setFont(u8g2_font_6x10_tr);
    char web[24]; snprintf(web, sizeof web, "WEB %s", ip.c_str());
    center(64, 63, web);
  } else {
    ui.drawHLine(5,59,118);
    if(synced) ui.drawDisc(5+tmv.tm_sec*117/59,59,2);
  }
}
static void header(const Snapshot& s,const char* clock) {
  const SessionView& v=s.view;
  const bool alert = s.alert[0] && millis()-s.alertMs < 60000;
  const bool bp = !isnan(s.sys) && !isnan(s.dia) && (millis()/4000)%2;
  char text[24];
  if (alert && (v.phase!=Phase::Motion || !strcmp(s.alert,"TE NGA"))) snprintf(text,sizeof text,"%.12s",s.alert);
  else if (v.phase==Phase::Motion) strcpy(text,"GIU TAY YEN");
  else if (bp) snprintf(text,sizeof text,"~%d/%d",(int)s.sys,(int)s.dia);
  else if (!s.okMax) strcpy(text,"LOI CAM BIEN");
  else if (v.phase==Phase::Settling) snprintf(text,sizeof text,"ON DINH %u/3",v.stableSec);
  else if (v.phase==Phase::Weak) strcpy(text,"TIN HIEU YEU");
  else if (v.phase==Phase::Mean) strcpy(text,"TRUNG BINH");
  else strcpy(text,"DANG DO");
  ui.drawRBox(0,0,91,14,4);
  ui.setDrawColor(0);
  if (alert) {
    if ((millis()/500)%2==0) {ui.drawBox(7,2,2,6);ui.drawBox(7,10,2,2);}
  }
  else glyph(2,3,14,trace);
  title(text);
  ui.setDrawColor(1);
  if (v.seconds<30 || v.phase==Phase::Mean) {
    char timer[10];
    snprintf(timer,sizeof timer,"%us",v.seconds);
    ui.setFont(u8g2_font_6x10_tr); center(111,9,timer);
    ui.drawHLine(96,13,31);
    ui.drawBox(96,11,1+v.seconds,2);
  } else if (s.timeOk && clock[0]) {
    ui.setFont(u8g2_font_6x10_tr);
    center(111,10,clock);
    if (s.wifi) ui.drawBox(94,6,2,2);
  } else {
    glyph(96,3,12,wifi);
    if (!s.wifi) ui.drawLine(96,2,106,12);
    for (int i=0; i<4; ++i) {
      int h = s.ppg.valid && s.ppg.sqi >= (i+1)*0.2f ? 3+2*i : 1;
      ui.drawBox(112+4*i,12-h,3,h);
    }
  }
}

static void reading(int centerX, float value, bool valid, bool percent) {
  char num[12];
  if (!valid || !isfinite(value)) {
    ui.drawRBox(centerX-12,26,10,3,1);
    ui.drawRBox(centerX+2,26,10,3,1);
  } else {
    snprintf(num,sizeof num,"%d",int(lroundf(value)));
    ui.setFont(percent && value >= 99.5f ? u8g2_font_logisoso16_tn : u8g2_font_logisoso18_tn);
    center(centerX,37,num);
  }
  if (percent) {
    ui.setFont(u8g2_font_5x8_tr);
    ui.drawStr(122,24,"%");
  }
}

static void lower(const Snapshot& s,uint16_t hide) {
  char b[20];
  if (!(hide & (1u<<AL_TEMP))) glyph(5,46,9,thermometer);
  ui.setFont(u8g2_font_helvB10_tr);
  if (s.okTemp && isfinite(s.temp)) snprintf(b,sizeof b,"%.1f",s.temp);
  else strcpy(b,"--");
  center(32,59,b);
  ui.drawCircle(49,50,1);
  ui.setFont(u8g2_font_6x10_tr);
  ui.drawStr(52,59,"C");
  if (s.okTemp && !s.tempStable) ui.drawHLine(52,61,5);
  if (!(hide & (1u<<AL_GSR))) glyph(68,47,10,bolt);
  ui.setFont(u8g2_font_5x8_tr);
  ui.drawStr(80,(s.gsrContact && !s.gsrBaseReady) ? 53 : 58,"GSR");
  if (s.gsrContact && s.gsrBaseReady && isfinite(s.gsrRel)) {
    snprintf(b,sizeof b,"%+d%%",int(lroundf(s.gsrRel)));
    ui.setFont(strlen(b) > 4 ? u8g2_font_6x10_tr : u8g2_font_helvB08_tr);
    center(111,58,b);
  } else if (s.gsrContact && isfinite(s.gsrMv)) {
    ui.drawStr(80,62,"mV");
    snprintf(b,sizeof b,"%.0f",s.gsrMv);
    ui.setFont(u8g2_font_helvB08_tr);
    center(111,58,b);
  } else {
    ui.setFont(u8g2_font_helvB10_tr);
    center(111,59,"--");
  }
}

// Te nga khi vong da tuot khoi tay: van phai thay canh bao, khong quay ve dong ho.
static void fallScreen(const Snapshot& s) {
  const bool blink=(millis()/500)%2;
  if (blink) { ui.drawRBox(0,0,128,18,4); ui.setDrawColor(0); }
  else ui.drawRFrame(0,0,128,18,4);
  ui.setFont(u8g2_font_helvB10_tr);
  center(64,14,"NGHI NGO TE NGA");
  ui.setDrawColor(1);
  ui.setFont(u8g2_font_6x10_tr);
  center(64,36,"KIEM TRA NGUOI DEO");
  char b[24];
  snprintf(b,sizeof b,"%lu giay truoc",(unsigned long)((millis()-s.alertMs)/1000));
  center(64,54,b);
}

bool displayDraw(const Snapshot& liveData, const char* clock) {
  ui.clearBuffer();
  const bool fallOn=liveData.alert[0] && !strcmp(liveData.alert,"TE NGA") && millis()-liveData.alertMs<60000;
  if (fallOn && !liveData.view.worn()) { fallScreen(liveData); return flushPanel(); }
  const uint32_t code=pairingCode();
  if(code && !liveData.alert[0]) {
    ui.setFont(u8g2_font_6x10_tr);
    glyph(9,3,12,wifi);
    center(73,11,"MA GHEP NOI");
    ui.drawHLine(4,15,120);
    char digits[12];snprintf(digits,sizeof digits,"%06lu",(unsigned long)code);
    ui.setFont(u8g2_font_logisoso24_tn);
    center(64,45,digits);
    ui.setFont(u8g2_font_6x10_tr);
    center(64,60,"vong01.local");
    return flushPanel();
  }
  if (!liveData.view.worn()) { idleScreen(liveData); return flushPanel(); }
  Snapshot s=liveData;
  const SessionView& v=s.view;
  const uint16_t hide=(millis()/500)%2 ? v.warning : 0;
  if (v.phase==Phase::Mean && !v.warning) {
    s.temp=v.temp; s.gsrMv=v.mv; s.gsrRel=v.rel;
    s.gsrContact=isfinite(v.mv); s.gsrBaseReady=isfinite(v.rel);
  }
  header(s,clock);
  if (!(hide & ((1u<<AL_HR_LOW)|(1u<<AL_HR_HIGH)))) glyph(4,17,16,heart);
  if (!(hide & (1u<<AL_SPO2_LOW))) glyph(69,17,12,drop);
  ui.setFont(u8g2_font_5x8_tr);
  ui.drawStr(5,40,"BPM");
  ui.drawStr(65,40,"SpO2");
  reading(42,v.warning ? s.ppg.hr : v.hr,v.accepted(),false);
  reading(104,v.warning ? s.ppg.spo2 : v.sp,v.accepted(),true);
  ui.drawVLine(63,18,21);
  ui.drawHLine(3,43,57);
  ui.drawHLine(67,43,58);
  ui.drawVLine(63,48,12);
  lower(s,hide);
  return flushPanel();
}

bool displayBoot(bool pulse, bool temp, bool motion) {
  ui.clearBuffer();
  glyph(7,3,16,heart);
  ui.setFont(u8g2_font_helvB10_tr);
  ui.drawStr(30,15,"VONG DEO");
  glyph(108,7,14,trace);
  ui.drawHLine(4,20,120);
  const char* names[]={"MAX30102","MAX30205","MPU6050"};
  const bool ready[]={pulse,temp,motion};
  ui.setFont(u8g2_font_6x10_tr);
  for(int i=0;i<3;++i) {
    int y=32+14*i;
    ui.drawStr(22,y,names[i]);
    if(ready[i]) {
      ui.drawLine(6,y-3,9,y);
      ui.drawLine(9,y,15,y-6);
      ui.drawRBox(91,y-9,32,12,3);
      ui.setDrawColor(0);center(107,y,"OK");ui.setDrawColor(1);
    } else {
      ui.drawHLine(7,y-3,8);
      center(107,y,"CHO");
    }
  }
  return flushPanel();
}
