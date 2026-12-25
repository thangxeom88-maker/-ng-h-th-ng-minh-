// Local read-only dashboard. All socket/session operations run on the HTTPD task.
#include "config.h"
#if !DASHBOARD_ENABLED
// Trang web da tat trong config.h: giu cac ham rong de phan con lai khong phai sua.
#include <Arduino.h>
#include "dashboard.h"
#include "state.h"
void dashboardTick() {}
void dashboardSuspend() {}
void dashboardResume() {}
void dashboardInfo() { logmsg("# WEB dang tat (DASHBOARD_ENABLED 0 trong config.h)\n"); }
uint32_t pairingCode() { return 0; }
void scopePush(uint32_t) {}
void scopeReset() {}
#else
#include <Arduino.h>
#include <WiFi.h>
#include <ESPmDNS.h>
#include <ArduinoJson.h>
#include <esp_http_server.h>
#include <esp_random.h>
#include <atomic>
#include <sodium.h>
#include "dashboard.h"
#include "state.h"
#include "net.h"
#include "dashboard_page.h"

namespace {
constexpr uint8_t MAX_PEERS=6;
constexpr uint32_t PAIR_MS=60000;
constexpr uint32_t TOKEN_MS=8UL*3600*1000;
httpd_handle_t server=nullptr;
std::atomic<bool> pending{false};
std::atomic<uint32_t> pin{0}, pinStarted{0};
uint32_t lockStart=0, lastStart=0;
std::atomic<bool> paused{false};
// Bao ve viec bat/tat may chu giua tac vu loop() va tac vu mang
SemaphoreHandle_t serverMx() { static SemaphoreHandle_t m = xSemaphoreCreateMutex(); return m; }
bool locked=false, mdnsOk=false;
unsigned misses=0, nextKey=0;
struct Key { char token[33]; uint32_t since; };
Key keys[4]{};
struct Peer { bool allowed; uint32_t since; unsigned char sk[32]; uint32_t approval; };
portMUX_TYPE scopeMux=portMUX_INITIALIZER_UNLOCKED;
constexpr size_t SAMPLES=100;
struct Trace {
  uint32_t data[SAMPLES];
  unsigned head,count,acc,n;
} trace{};

bool lockedOut() {
  if (locked && millis()-lockStart>=PAIR_MS) {locked=false;misses=0;}
  return locked;
}
bool allowedHost(httpd_req_t* r, bool ws) {
  char host[64]{}, origin[96]{};
  if(httpd_req_get_hdr_value_str(r,"Host",host,sizeof host)!=ESP_OK) return false;
  String h(host); h.toLowerCase();
  if(h.endsWith(":80")) h.remove(h.length()-3);
  if(h!="vong01.local" && h!="vong01.local." && h!=WiFi.localIP().toString()) return false;
  if(!ws || !httpd_req_get_hdr_value_len(r,"Origin")) return true;
  if(httpd_req_get_hdr_value_str(r,"Origin",origin,sizeof origin)!=ESP_OK) return false;
  return String(origin)==String("http://")+host;
}
esp_err_t indexPage(httpd_req_t* r) {
  if(!allowedHost(r,false))return httpd_resp_send_err(r,HTTPD_403_FORBIDDEN,"Invalid host");
  httpd_resp_set_type(r,"text/html; charset=utf-8");
  httpd_resp_set_hdr(r,"Content-Encoding","gzip");
  httpd_resp_set_hdr(r,"Cache-Control","no-store");
  httpd_resp_set_hdr(r,"X-Frame-Options","DENY");
  httpd_resp_set_hdr(r,"Referrer-Policy","no-referrer");
  httpd_resp_set_hdr(r,"Content-Security-Policy","default-src 'self'; script-src 'unsafe-inline'; style-src 'unsafe-inline'; img-src data:; connect-src 'self' ws:; frame-ancestors 'none'; base-uri 'none'; form-action 'none'");
  return httpd_resp_send(r,reinterpret_cast<const char*>(pageGzip),sizeof(pageGzip));
}
esp_err_t reply(httpd_req_t* r,const char* json) {
  httpd_ws_frame_t out{};
  out.type=HTTPD_WS_TYPE_TEXT; out.final=true;
  out.payload=(uint8_t*)json; out.len=strlen(json);
  return httpd_ws_send_frame(r,&out);
}
esp_err_t handleSocket(httpd_req_t* r) {
  if(r->method==HTTP_GET) {
    if(!allowedHost(r,true)) return ESP_FAIL;
    r->sess_ctx=calloc(1,sizeof(Peer));
    return r->sess_ctx ? ESP_OK : ESP_ERR_NO_MEM;
  }
  Peer* peer=static_cast<Peer*>(r->sess_ctx);
  if (!peer) return ESP_FAIL;
  httpd_ws_frame_t in{};
  if(httpd_ws_recv_frame(r,&in,0)!=ESP_OK || in.type!=HTTPD_WS_TYPE_TEXT || !in.len || in.len>900) return ESP_FAIL;
  char buf[901]{};
  in.payload=(uint8_t*)buf;
  if(httpd_ws_recv_frame(r,&in,in.len)!=ESP_OK || strlen(buf)!=in.len) return ESP_FAIL;
  if(!strcmp(buf,"PING")) return reply(r,"{\"type\":\"pong\"}");
  if(!strncmp(buf,"RESUME ",7) && in.len==39) {
    for(const Key& k:keys) if(k.token[0] && millis()-k.since<TOKEN_MS && !strcmp(buf+7,k.token)) {
      peer->allowed=true; peer->since=k.since;
      return reply(r,"{\"type\":\"ready\"}");
    }
    return reply(r,"{\"type\":\"expired\"}");
  }
  if(lockedOut()) return reply(r,"{\"type\":\"locked\"}");

  if(!strcmp(buf,"CONFIG") || !strncmp(buf,"SAVE ",5)){
    if(!peer->allowed || millis()-peer->since>=TOKEN_MS)return reply(r,R"({"type":"expired"})");
    const char* fail=R"({"type":"config_error"})";
    if(buf[0]=='C'){
      if(pairingCode())return reply(r,R"({"type":"busy"})");
      unsigned char pk[32];char hex[65],msg[130];
      if(crypto_box_keypair(pk,peer->sk))return reply(r,fail);
      sodium_bin2hex(hex,sizeof hex,pk,32);
      pinStarted=millis();peer->approval=pinStarted.load();pin=100000+esp_random()%900000;
      snprintf(msg,sizeof msg,R"({"type":"config","key":"%s"})",hex);
      return reply(r,msg);
    }
    if(!peer->approval || peer->approval!=pinStarted.load() || !pairingCode()) return reply(r,fail);
    unsigned char packet[450],plain[450]{};size_t n=0;
    if(sodium_hex2bin(packet,sizeof packet,buf+5,in.len-5,nullptr,&n,nullptr)||n<=72||
       crypto_box_open_easy(plain,packet+56,n-56,packet+32,packet,peer->sk))return reply(r,fail);
    JsonDocument j;
    auto err=deserializeJson(j,plain,n-72);
    sodium_memzero(plain,sizeof plain);
    if(err || !j["pin"].is<unsigned>() || j["pin"].as<unsigned>()!=pairingCode()){
      if(++misses>=5){pin=0;locked=true;lockStart=millis();return reply(r,R"({"type":"locked"})");}
      return reply(r,R"({"type":"wrong_code"})");
    }
    peer->approval=0;pin=0;misses=0;sodium_memzero(peer->sk,32);
    const char* a=j["a"]|""; const char* b=j["b"]|"";
    if(j["kind"]=="wifi" && strlen(b)<=63 && netWiFiSetup(a,b))return reply(r,R"({"type":"wifi_trial"})");
    if(j["kind"]=="bot" && setBot(a,b))return reply(r,R"({"type":"bot_saved"})");
    return reply(r,fail);
  }
  if(!strcmp(buf,"PAIR")) {
    if(!pairingCode()) {
      pinStarted=millis();
      pin=100000+(esp_random()%900000);
    }
    char msg[72];
    snprintf(msg,sizeof msg,"{\"type\":\"pair\",\"ttl\":%u}",(unsigned)((PAIR_MS-(millis()-pinStarted.load())+999)/1000));
    return reply(r,msg);
  }
  if(!strncmp(buf,"PIN ",4) && in.len==10) {
    uint32_t expected=pairingCode();
    if(!expected) return reply(r,"{\"type\":\"expired\"}");
    char digits[12]; snprintf(digits,sizeof digits,"%06lu",(unsigned long)expected);
    if(strcmp(buf+4,digits)) {
      if(++misses>=5) {
        pin=0;lockStart=millis();locked=true;
        return reply(r,"{\"type\":\"locked\"}");
      }
      return reply(r,"{\"type\":\"invalid\"}");
    }
    pin=0; misses=0;
    Key& k=keys[nextKey++%4];
    uint8_t nonce[16]; esp_fill_random(nonce,sizeof nonce);
    for(unsigned i=0;i<sizeof nonce;i++)snprintf(k.token+2*i,3,"%02x",nonce[i]);
    peer->allowed=true; peer->since=k.since=millis();
    char msg[80]; snprintf(msg,sizeof msg,"{\"type\":\"ready\",\"token\":\"%s\"}",k.token);
    return reply(r,msg);
  }
  return reply(r,"{\"type\":\"pair_required\"}");
}
void publish(void*) {
  pending=false;
  int fds[MAX_PEERS]; size_t n=MAX_PEERS;
  if(httpd_get_client_list(server,&n,fds)!=ESP_OK)return;
  int recipients=0;
  for(size_t i=0;i<n;i++) {
    int f=fds[i];
    if(httpd_ws_get_fd_info(server,f)!=HTTPD_WS_CLIENT_WEBSOCKET)continue;
    const Peer* p=(Peer*)httpd_sess_get_ctx(server,f);
    if(!p || !p->allowed)continue;
    if(millis()-p->since>=TOKEN_MS) {httpd_sess_trigger_close(server,f);continue;}
    fds[recipients++]=f;
  }
  if(!recipients)return;
  Snapshot s;
  if(xSemaphoreTake(liveMx,pdMS_TO_TICKS(20))!=pdTRUE)return;
  s=live;
  xSemaphoreGive(liveMx);
  const auto& v=s.view;
  const bool worn=v.worn(), valid=v.accepted();
  const char* states[]={"idle","motion","settling","weak","live","mean"};
  JsonDocument doc;
  doc["type"]="sample"; doc["device"]=DEVICE_ID;
  doc["ms"]=s.sampleMs; doc["session"]=s.sessionStart;
  doc["phase"]=states[(int)v.phase]; doc["elapsed"]=v.seconds; doc["stable"]=v.stableSec;
  doc["bot"]=botEnabled();doc["ssid"]=WiFi.SSID();doc["rssi"]=WiFi.RSSI();
  char stamp[26];netTimestamp(stamp,sizeof stamp);doc["time"]=stamp;
  auto number=[&](const char* k,float f,float scale) {
    if(isfinite(f)) doc[k]=roundf(f*scale)/scale;
    else doc[k]=nullptr;
  };
  number("bpm",valid ? (v.warning?s.ppg.hr:v.hr):NAN,10);
  number("spo2",valid ? (v.warning?s.ppg.spo2:v.sp):NAN,10);
  number("tempC",s.okTemp && worn ? (v.warning?s.temp:v.temp):NAN,100);
  number("gsrMv",worn && s.gsrContact ? (v.warning?s.gsrMv:v.mv):NAN,1);
  number("gsrPct",worn && s.gsrContact ? (v.warning?s.gsrRel:v.rel):NAN,10);
  number("motionG",worn && s.okMpu ? s.motion:NAN,1000);
  number("sqi",worn ? s.ppg.sqi:NAN,100);
  doc["tempReady"]=s.tempStable;doc["warn"]=v.warning;
  doc["fall"]=s.alert[0] && !strcmp(s.alert,"TE NGA") && millis()-s.alertMs<60000;
  doc["sensors"]["oled"]=s.okOled; doc["sensors"]["pulse"]=s.okMax;
  doc["sensors"]["temp"]=s.okTemp; doc["sensors"]["imu"]=s.okMpu;
  JsonArray ir=doc["ir"].to<JsonArray>();
  if(worn && s.okMax) {
    Trace b;
    portENTER_CRITICAL(&scopeMux); b=trace; portEXIT_CRITICAL(&scopeMux);
    for(unsigned i=0;i<b.count;i++)ir.add(b.data[(b.head+SAMPLES-b.count+i)%SAMPLES]);
  }
  static char text[2048];
  if(doc.overflowed() || measureJson(doc)>=sizeof text)return;
  httpd_ws_frame_t f{}; f.type=HTTPD_WS_TYPE_TEXT; f.final=true;
  f.len=serializeJson(doc,text,sizeof text); f.payload=(uint8_t*)text;
  for(int i=0;i<recipients;i++) {
    if(httpd_ws_send_frame_async(server,fds[i],&f)!=ESP_OK)httpd_sess_trigger_close(server,fds[i]);
    else httpd_sess_update_lru_counter(server,fds[i]);
  }
}
} // namespace

void scopeReset() {
  portENTER_CRITICAL(&scopeMux);
  trace.head=trace.count=trace.acc=trace.n=0;
  portEXIT_CRITICAL(&scopeMux);
}
void scopePush(uint32_t ir) {
  portENTER_CRITICAL(&scopeMux);
  trace.acc+=ir;
  if(++trace.n==5) {
    trace.data[trace.head]=trace.acc/5;
    trace.head=(trace.head+1)%SAMPLES;
    if(trace.count<SAMPLES)++trace.count;
    trace.acc=trace.n=0;
  }
  portEXIT_CRITICAL(&scopeMux);
}
uint32_t pairingCode() {
  uint32_t code=pin.load();
  return code && millis()-pinStarted.load()<PAIR_MS ? code : 0;
}
void dashboardInfo() {
  if(!server || !netWifiUp()) { logmsg("# WEB offline\n");return; }
  logmsg("# WEB http://%s/ ws=/ws mdns=%d heap=%u\n", WiFi.localIP().toString().c_str(),int(mdnsOk),(unsigned)ESP.getFreeHeap());
  uint32_t code=pairingCode();
  if(code) logmsg("# PAIR %06lu\n",(unsigned long)code);
}
// Tac vu mang goi truoc khi mo ket noi TLS (Sheets, Telegram): tat may chu web de tra RAM lien khoi.
// Trinh duyet tu noi lai sau vai giay bang ma phien da luu, khong phai nhap lai ma.
void dashboardSuspend() {
  paused = true;
  xSemaphoreTake(serverMx(), portMAX_DELAY);
  if (server) { httpd_stop(server); server = nullptr; }
  pending = false;
  xSemaphoreGive(serverMx());
}
void dashboardResume() { paused = false; lastStart = 0; }

void dashboardTick() {
  static uint32_t tick=0;
  const uint32_t now=millis();
  if(now-tick<1000)return;
  tick=now;
  if(!netWifiUp() || paused)return;
  if(xSemaphoreTake(serverMx(), 0)!=pdTRUE)return;
  struct Unlock { ~Unlock(){ xSemaphoreGive(serverMx()); } } unlock;
  if(paused)return;
  if(!server) {
    if(lastStart && now-lastStart<10000)return;
    lastStart=now;
    httpd_config_t cfg=HTTPD_DEFAULT_CONFIG();
    cfg.core_id=0; cfg.task_priority=2; cfg.stack_size=14336;
    cfg.lru_purge_enable=true; cfg.max_open_sockets=MAX_PEERS;
    cfg.recv_wait_timeout=2; cfg.send_wait_timeout=2;
    if(sodium_init()<0)return;
    if(httpd_start(&server,&cfg)!=ESP_OK){server=nullptr;return;}
    httpd_uri_t page{}; page.uri="/"; page.method=HTTP_GET; page.handler=indexPage;
    httpd_uri_t stream{}; stream.uri="/ws"; stream.method=HTTP_GET;
    stream.handler=handleSocket; stream.is_websocket=true;
    if(httpd_register_uri_handler(server,&page)!=ESP_OK || httpd_register_uri_handler(server,&stream)!=ESP_OK) {
      httpd_stop(server);server=nullptr;return;
    }
    if(!mdnsOk){ mdnsOk=MDNS.begin("vong01"); if(mdnsOk)MDNS.addService("http","tcp",80); }
    static bool announced=false;
    if(!announced){ announced=true; dashboardInfo(); }
  }
  if(!pending.exchange(true) && httpd_queue_work(server,publish,nullptr)!=ESP_OK)pending=false;
}

#endif  // DASHBOARD_ENABLED
