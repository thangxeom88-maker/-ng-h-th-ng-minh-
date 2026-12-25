// net.cpp - xem net.h
#include "net.h"
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <UniversalTelegramBot.h>
#include <time.h>
#include <Preferences.h>
#include <esp_sntp.h>
#include <esp_crt_bundle.h>
#include "config.h"
#include "secrets.h"
#include "state.h"
#include "dashboard.h"

// Bo chung chi goc Mozilla co san trong core ESP32 3.x: dung cho ca Google va Telegram,
// khong phu thuoc chung chi cu kem thu vien UniversalTelegramBot.
extern const uint8_t caBundleStart[] asm("_binary_x509_crt_bundle_start");
extern const uint8_t caBundleEnd[] asm("_binary_x509_crt_bundle_end");
// setCACertBundle() cua thu vien nap lai bo chung chi o moi lan goi; manh bo nho no cap nam giua
// vung RAM trong va cat doi khoi lien lon nhat. O day bo chung chi chi nap MOT lan luc khoi dong
// (netStart), moi ket noi chi gan vao.
class BundleClient : public WiFiClientSecure {
 public:
  explicit BundleClient(bool verify = true) {
    if (verify) { attach_ssl_certificate_bundle(sslclient.get(), true); _use_ca_bundle = true; }
    else setInsecure();
    setHandshakeTimeout(15);
  }
};

static SemaphoreHandle_t qMx;
static SheetRow rows[SHEET_BUFFER_ROWS];
static int rHead = 0, rCount = 0;                 // hang doi vong: dong cu nhat o rHead
static uint32_t bootId = 0, rowSeq = 0;   // ma dong = bootId-seq, Apps Script bo dong trung
static char tg[10][400]; static int tHead = 0, tCount = 0;
static volatile bool wifiUp = false, timeSet = false;
static uint32_t sheetOk = 0, sheetFail = 0, tgOk = 0, tgFail = 0;

// Only the networking task writes the saved profile. The serial interface
// accepts a replacement, and never returns the passphrase.
struct Profile { char name[33]; char pass[65]; };
static QueueHandle_t profileQ;
static volatile bool configured=false, syncedViaNtp=false;
enum class Join { Empty, Connecting, Online, Retry, Invalid, StorageError };
static volatile Join joinState=Join::Empty;
static void onTimeSync(struct timeval*) { syncedViaNtp=true; timeSet=true; }

static bool readProfile(Profile& dst) {
  Preferences nv;
  bool found=false;
  if(nv.begin("vong-wifi",true)) {
    found = nv.getBytesLength("net")==sizeof dst && nv.getBytes("net",&dst,sizeof dst)==sizeof dst;
    nv.end();
  }
  if(found && dst.name[0] && !dst.name[32] && !dst.pass[64]) return true;
  if(strcmp(WIFI_SSID,"TEN_WIFI") && WIFI_SSID[0]) {
    strlcpy(dst.name,WIFI_SSID,sizeof dst.name);
    strlcpy(dst.pass,WIFI_PASS,sizeof dst.pass);
    return true;
  }
  dst=Profile{};
  return false;
}
static bool saveProfile(const Profile& src) {
  Preferences nv;
  if (!nv.begin("vong-wifi",false)) return false;
  const bool ok=nv.putBytes("net",&src,sizeof src)==sizeof src;
  nv.end();
  return ok;
}
bool netWiFiSetup(const char* ssid, const char* pass) {
  if(!profileQ || !ssid[0] || strlen(ssid)>32 || strlen(pass)>64 || strlen(pass)<8) return false;
  Profile pending{};
  strlcpy(pending.name,ssid,sizeof pending.name);
  strlcpy(pending.pass,pass,sizeof pending.pass);
  const bool ok=xQueueOverwrite(profileQ,&pending)==pdTRUE;
  memset(&pending,0,sizeof pending);
  return ok;
}
void netWiFiStatus() {
  const char* names[]={"EMPTY","JOINING","ONLINE","RETRY","INVALID","SAVE_ERROR"};
  uint64_t chip=ESP.getEfuseMac();
  char stamp[24]; netTimestamp(stamp,sizeof stamp);
  Serial.printf("VONGWIFI %012llX %s saved=%d ntp=%d clock=%s\n",
                (unsigned long long)chip,names[(int)joinState],int(configured),int(syncedViaNtp),stamp);
}
bool netConfigured() { return configured; }

struct BotCfg {char id[24]; char token[100];};
static BotCfg botCfg{};
static unsigned revision=0;
static volatile bool enabled=false;
bool botEnabled(){return enabled;}
static bool tgConfigured(){return enabled;}
bool setBot(const char* id,const char* token){
  if(!*id || strlen(id)>=24 || strlen(token)>=100)return false;
  const char* p=id+(*id=='-');
  if(!*p || *p=='0' || strspn(p,"0123456789")!=strlen(p))return false;
  const char* sep=strchr(token,':');
  if(!sep || sep==token || strspn(token,"0123456789")!=size_t(sep-token) ||
     strlen(sep+1)<30 || strspn(sep+1,"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-")!=strlen(sep+1))return false;
  BotCfg b{};strlcpy(b.id,id,sizeof b.id);strlcpy(b.token,token,sizeof b.token);
  Preferences nv;
  if(!nv.begin("vong-wifi",false))return false;
  bool ok=nv.putBytes("bot",&b,sizeof b)==sizeof b;nv.end();
  if(ok){xSemaphoreTake(qMx,portMAX_DELAY);botCfg=b;revision++;tHead=tCount=0;enabled=true;xSemaphoreGive(qMx);}
  return ok;
}
static bool sheetConfigured() { return SHEETS_ENABLED && String(WEBAPP_URL).indexOf("MA_TRIEN_KHAI") < 0; }
bool netWifiUp() { return wifiUp; }

bool netTimeOk() {
  if (timeSet) return true;
  time_t t = time(nullptr);
  if (t > 1700000000) timeSet = true;
  return timeSet;
}

void netTimestamp(char* buf, size_t n) {
  if (netTimeOk()) { time_t t = time(nullptr) + TZ_OFFSET_SEC; struct tm tmv; gmtime_r(&t, &tmv); strftime(buf, n, "%Y-%m-%d %H:%M:%S", &tmv); }
  else snprintf(buf, n, "t+%lus", (unsigned long)(millis() / 1000));
}

void netClock(char* buf, size_t n) {
  if (netTimeOk()) { time_t t = time(nullptr) + TZ_OFFSET_SEC; struct tm tmv; gmtime_r(&t, &tmv); strftime(buf, n, "%H:%M", &tmv); }
  else if (n) buf[0] = 0;
}

bool netQueueTelegram(const char* text) {
  if (!tgConfigured()) return false;
  xSemaphoreTake(qMx, portMAX_DELAY);
  if (tCount == 10) { tHead = (tHead + 1) % 10; tCount--; }           // day: bo tin cu nhat
  strlcpy(tg[(tHead + tCount) % 10], text, sizeof tg[0]); tCount++;
  xSemaphoreGive(qMx);
  return true;
}

void netQueueRow(const SheetRow& r) {
  if (!sheetConfigured()) return;
  xSemaphoreTake(qMx, portMAX_DELAY);
  if (rCount == SHEET_BUFFER_ROWS) { rHead = (rHead + 1) % SHEET_BUFFER_ROWS; rCount--; }  // mat mang lau: ghi de dong cu nhat
  SheetRow& d = rows[(rHead + rCount) % SHEET_BUFFER_ROWS];
  d = r; d.seq = ++rowSeq; rCount++;
  xSemaphoreGive(qMx);
}

void netStatus(char* buf, size_t n) {
  snprintf(buf, n, "WiFi:%s IP:%s gio:%s | Sheets cho:%d ok:%lu loi:%lu | Telegram cho:%d ok:%lu loi:%lu",
           wifiUp ? "co" : "khong", wifiUp ? WiFi.localIP().toString().c_str() : "-", netTimeOk() ? "da dong bo" : "chua",
           rCount, (unsigned long)sheetOk, (unsigned long)sheetFail, tCount,
           (unsigned long)tgOk, (unsigned long)tgFail);
}

// ---- gui ----
static void num(String& s, float v, int dec) {
  if (isnan(v)) { s += "\"\""; return; }
  char b[16]; snprintf(b, sizeof b, "%.*f", dec, v); s += b;
}
static void str(String& s, const char* v) {         // chuoi JSON (noi dung do firmware tao, chi can thoat " va \)
  s += '"';
  for (const char* p = v; *p; p++) { if (*p == '"' || *p == '\\') s += '\\'; s += *p; }
  s += '"';
}

// Dong tao truoc khi dong bo NTP mang nhan "t+123s": doi sang gio that luc gui.
static void fixStamp(char* ts, size_t n, uint32_t ms) {
  if (ts[0] != 't' || !netTimeOk()) return;
  const time_t t = time(nullptr) - (time_t)((millis() - ms) / 1000) + TZ_OFFSET_SEC;
  struct tm tmv; gmtime_r(&t, &tmv); strftime(ts, n, "%Y-%m-%d %H:%M:%S", &tmv);
}
static void rowId(String& s, char kind, uint32_t seq) {
  char b[24]; snprintf(b, sizeof b, "%08lX-%c%lu", (unsigned long)bootId, kind, (unsigned long)seq); str(s, b);
}

// Mot yeu cau HTTPS, khong tu theo chuyen huong. HTTPClient cua core 3.2.0 giu ket noi cu khi
// chuyen huong, ton gap doi RAM cho TLS; o day ket noi dong han truoc khi mo ket noi moi.
static int httpsOnce(const char* url, const String* body, String& resp, String& location, char* err, size_t en) {
  BundleClient c;
  HTTPClient http;
  http.setTimeout(15000);
  http.setReuse(false);
  if (!http.begin(c, url)) { strlcpy(err, "URL khong hop le", en); return -100; }
  http.setFollowRedirects(HTTPC_DISABLE_FOLLOW_REDIRECTS);
  const char* keys[] = {"Location"};
  http.collectHeaders(keys, 1);
  int code;
  if (body) { http.addHeader("Content-Type", "application/json"); code = http.POST(*body); }
  else code = http.GET();
  if (code == 200) resp = http.getString();
  else if (code >= 300 && code < 400) location = http.header("Location");
  else if (code < 0) c.lastError(err, en);
  http.end();
  c.stop();
  return code;
}

static bool postSheet(const String& body, int expectRows) {
  String resp, loc, loc2;
  char err[96] = "";
  // Apps Script ghi du lieu ngay khi nhan POST, roi tra 302 toi trang ket qua tren googleusercontent.com
  int code = httpsOnce(WEBAPP_URL, &body, resp, loc, err, sizeof err);
  if (code >= 300 && code < 400 && loc.startsWith("https://")) {
    code = httpsOnce(loc.c_str(), nullptr, resp, loc2, err, sizeof err);
  }
  const bool ok = code == 200 && resp.toInt() == expectRows;
  if (!ok) {
    if (code == 200 && resp.indexOf("<!DOCTYPE") >= 0) {
      const int a = resp.indexOf("<title>"), b = resp.indexOf("</title>");
      logmsg("# Sheets loi: Apps Script bao loi \"%s\". Mo Apps Script > Thuc thi (Executions) de xem chi tiet\n",
             (a >= 0 && b > a) ? resp.substring(a + 7, b).c_str() : "?");
      return false;
    }
    logmsg("# Sheets loi: HTTP %d %s %s | heap %u, khoi lon nhat %u\n", code,
           code < 0 ? HTTPClient::errorToString(code).c_str() : resp.substring(0, 60).c_str(), err,
           (unsigned)ESP.getFreeHeap(), (unsigned)ESP.getMaxAllocHeap());
    if (code == 200 && resp.startsWith("denied")) logmsg("# -> SHEET_KEY khong khop SECRET trong Apps Script\n");
  }
  return ok;
}

static void sendRows() {
  int n; SheetRow batch[SHEET_BATCH_MAX];
  xSemaphoreTake(qMx, portMAX_DELAY);
  n = rCount < SHEET_BATCH_MAX ? rCount : SHEET_BATCH_MAX;
  for (int i = 0; i < n; i++) batch[i] = rows[(rHead + i) % SHEET_BUFFER_ROWS];
  xSemaphoreGive(qMx);
  if (!n) return;
  String b; b.reserve(160 * n + 120);
  b += "{\"key\":"; str(b, SHEET_KEY); b += ",\"sheet\":\"DuLieu\",\"rows\":[";
  for (int i = 0; i < n; i++) {
    SheetRow& r = batch[i];
    fixStamp(r.ts, sizeof r.ts, r.ms);
    if (i) b += ',';
    b += '['; str(b, r.ts); b += ','; str(b, DEVICE_ID);
    b += ','; num(b, r.hr, 0); b += ','; num(b, r.spo2, 0); b += ','; num(b, r.temp, 2);
    b += ','; num(b, r.gsrMv, 0); b += ','; num(b, r.gsrRel, 1); b += ','; num(b, r.sys, 0);
    b += ','; num(b, r.dia, 0); b += ','; num(b, r.sqi, 2); b += ','; b += String(r.flags);
    b += ','; rowId(b, 'd', r.seq); b += ']';
  }
  b += "]}";
  if (postSheet(b, n)) {
    sheetOk += n;
    logmsg("# Sheets: da ghi %d dong vao DuLieu\n", n);
    xSemaphoreTake(qMx, portMAX_DELAY);           // chi xoa nhung dong da gui (dong cu co the da bi ghi de)
    const int drop = n < rCount ? n : rCount;
    rHead = (rHead + drop) % SHEET_BUFFER_ROWS; rCount -= drop;
    xSemaphoreGive(qMx);
  } else sheetFail++;
}

static void sendTelegram() {
  static char msg[400];
  xSemaphoreTake(qMx, portMAX_DELAY);
  BotCfg b=botCfg; unsigned rev=revision;
  const bool any = tCount > 0; if (any) strlcpy(msg, tg[tHead], sizeof msg);
  xSemaphoreGive(qMx);
  if (!any) return;
  BundleClient c;                                  // bo chung chi Mozilla (chung chi kem thu vien da cu)
  UniversalTelegramBot bot(b.token, c);
  if (bot.sendMessage(b.id, msg, "")) {
    tgOk++;
    xSemaphoreTake(qMx, portMAX_DELAY);
    if (rev==revision && tCount) { tHead = (tHead + 1) % 10; tCount--; }
    xSemaphoreGive(qMx);
  } else {
    tgFail++;
    char err[96] = ""; c.lastError(err, sizeof err);
    logmsg("# Telegram gui loi (%s) | heap %u, khoi lon nhat %u, se thu lai\n", err[0] ? err : "bot tu choi: kiem tra token/chat ID",
           (unsigned)ESP.getFreeHeap(), (unsigned)ESP.getMaxAllocHeap());
  }
}

static volatile bool testReq = false;
void netRequestTest() { testReq = true; if (!wifiUp) logmsg("# NET: chua co Wi-Fi\n"); }

// Thu ket noi TLS truc tiep, in loi cu the cua mbedTLS de biet vi sao Sheets/Telegram khong gui duoc.
static void runNetTest() {
  logmsg("# NET heap %u B, khoi lon nhat %u B, RSSI %d dBm, DNS %s, gateway %s\n", (unsigned)ESP.getFreeHeap(),
         (unsigned)ESP.getMaxAllocHeap(), (int)WiFi.RSSI(), WiFi.dnsIP().toString().c_str(), WiFi.gatewayIP().toString().c_str());
  struct T { const char* host; bool ca; };
  const T tests[] = {{"script.google.com", true}, {"script.googleusercontent.com", true}, {"api.telegram.org", true}};
  for (const T& t : tests) {
    IPAddress ip;
    const bool dns = WiFi.hostByName(t.host, ip);
    BundleClient c(t.ca);
    const uint32_t t0 = millis();
    const bool ok = dns && c.connect(t.host, 443);
    char err[96] = "";
    if (dns && !ok) c.lastError(err, sizeof err);
    logmsg("# NET %s (%s): DNS %s %s, TLS %s sau %lu ms %s | khoi lon nhat %u\n", t.host, t.ca ? "kiem tra chung chi" : "khong kiem tra",
           dns ? "ok" : "LOI", dns ? ip.toString().c_str() : "", ok ? "OK" : "LOI",
           (unsigned long)(millis() - t0), err, (unsigned)ESP.getMaxAllocHeap());
    c.stop();
    vTaskDelay(pdMS_TO_TICKS(200));
  }
  logmsg("# NET xong. Thap nhat tung con %u B trong.\n", (unsigned)ESP.getMinFreeHeap());
}

static void netTask(void*) {
  uint32_t lastTry = 0, lastSheet = 0, lastTgFail = 0;
  uint32_t lastSyncRequest=0;
  uint8_t attempts=0;
  Profile saved{}, current{};
  configured=readProfile(saved);
  current=saved;
  bool trial=false, connectNow=configured, radio=false, wasUp=false;
  WiFi.persistent(false);
  esp_sntp_set_time_sync_notification_cb(onTimeSync);
  for (;;) {
    const uint32_t now = millis();
    if(xQueueReceive(profileQ,&current,0)==pdTRUE) {
      trial=true; connectNow=true; syncedViaNtp=false; attempts=0;
    }
    wifiUp=radio && WiFi.status()==WL_CONNECTED;
    if(!wifiUp && trial && !connectNow && now-lastTry>=18000) {
      trial=false;
      WiFi.disconnect(false,false);
      current=saved;
      joinState=Join::Invalid;
      if (!configured) { WiFi.mode(WIFI_OFF); radio=false; }
    }
    // Short retries on startup, then back off to conserve battery out of range.
    const uint32_t retryMs = attempts<3 ? 8500UL : 30000UL;
    if(connectNow || (!wifiUp && configured && !trial && now-lastTry>=retryMs)) {
      if (!radio) {
        WiFi.mode(WIFI_STA);
        WiFi.setAutoReconnect(false);
        radio=true;
      } else WiFi.disconnect(false,false,500);
      if(attempts<3) ++attempts;
      WiFi.setSleep(attempts>=3);
      connectNow=false; wifiUp=false; lastTry=now;
      joinState=Join::Connecting;
      WiFi.begin(current.name,current.pass);
      logmsg("# Wi-Fi connecting\n");
    } else if(!wifiUp && !trial && configured && joinState!=Join::Invalid && now-lastTry>=15000) {
      joinState=Join::Retry;
    }
    if (wasUp && !wifiUp) logmsg("# Mat Wi-Fi\n");
    if (wifiUp) {
      if (!wasUp) {
        WiFi.setSleep(true);
        attempts=0;
      }
      if(trial && WiFi.SSID()==current.name) {
        if(saveProfile(current)) {
          saved=current; configured=true; joinState=Join::Online;
        } else joinState=Join::StorageError;
        trial=false;
      } else if(!trial && joinState!=Join::StorageError) joinState=Join::Online;
      if(!wasUp || (!syncedViaNtp && now-lastSyncRequest>=30000)) {
        lastSyncRequest=now;
        configTime(0,0,"time.google.com","pool.ntp.org","time.cloudflare.com");
        logmsg("# Wi-Fi connected, requesting NTP\n");
      }
      const bool tgDue = tCount && (lastTgFail == 0 || now - lastTgFail > 30000);
      const bool sheetDue = sheetConfigured() && rCount && (now - lastSheet > SHEET_SEND_MS || rCount >= SHEET_BATCH_MAX);
      if (tgDue || sheetDue || testReq) {
        dashboardSuspend();                       // nhuong RAM cho TLS
        vTaskDelay(pdMS_TO_TICKS(150));
        if (tgDue) { const uint32_t before = tgFail; sendTelegram(); lastTgFail = (tgFail != before) ? now : 0; }
        if (sheetDue) { lastSheet = now; sendRows(); }
        if (testReq) { testReq = false; runNetTest(); }
        dashboardResume();
      }
    }
    wasUp=wifiUp;
    xSemaphoreTake(liveMx, portMAX_DELAY);
    live.wifi = wifiUp; live.timeOk = netTimeOk();
    xSemaphoreGive(liveMx);
    vTaskDelay(pdMS_TO_TICKS(350));
  }
}

void netStart() {
  esp_crt_bundle_set(caBundleStart, (size_t)(caBundleEnd - caBundleStart));   // mot lan, truoc khi Wi-Fi chiem RAM
  qMx = xSemaphoreCreateMutex();
  bootId = esp_random();
  Preferences nv;
  if(nv.begin("vong-wifi",true)){
    if(nv.getBytesLength("bot")==sizeof botCfg)enabled=nv.getBytes("bot",&botCfg,sizeof botCfg)==sizeof botCfg;
    nv.end();
  }
  if(!enabled && CHAT_ID[0] && strncmp(BOT_TOKEN,"123456789:ABC",13)){
    strlcpy(botCfg.id,CHAT_ID,sizeof botCfg.id);strlcpy(botCfg.token,BOT_TOKEN,sizeof botCfg.token);enabled=true;
  }
  profileQ=xQueueCreate(1,sizeof(Profile));
  xTaskCreatePinnedToCore(netTask, "net", 12288, nullptr, 1, nullptr, 0);
}
