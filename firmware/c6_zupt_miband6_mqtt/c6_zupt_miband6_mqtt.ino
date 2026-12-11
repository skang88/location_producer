// C6_ZUPT_MIBAND6_MQTT - XIAO ESP32-C6 / LSM6DS3 (0x6A) / BMP388 (0x77)
// Based on C6_STEP9_V2_ZUPT_MIBAND6_VITAL + Wi-Fi + ESP-IDF Async MQTT (WebSocket / TCP)
// Libraries: NimBLE-Arduino 2.x, Adafruit LSM6DS, Adafruit BMP3XX, Arduino ESP32 core 3.3.x
#include <Arduino.h>
#include <Wire.h>
#include <WiFi.h>
#include <mqtt_client.h>
#include <time.h>
#include <sys/time.h>
#include <Adafruit_LSM6DS33.h>
#include <Adafruit_BMP3XX.h>
#include <math.h>
#include <NimBLEDevice.h>
#include <Preferences.h>
#include <esp_random.h>
#include <esp_wifi.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>
#include <string.h>

#define FW_VERSION "C6_ZUPT_MIBAND6_MQTT_V1_0"

// ==========================================
// Default Network & Device Configuration (Overridable via Serial & NVS)
// ==========================================
static const char* DEFAULT_WIFI_SSID  = "Pixel_8415";
static const char* DEFAULT_WIFI_PASS  = "1q2w3e4r5t";
static const char* DEFAULT_BROKER_URI = "ws://mqtt.gnfire.opik.net:80/";
static const char* DEFAULT_DEVICE_ID  = "RESCUER_C6_01";
static const char* DEFAULT_BAND_MAC   = "e8:dc:7c:7f:e2:54";

static String cfgWifiSsid;
static String cfgWifiPass;
static String cfgBrokerUri;
static String cfgDeviceId;
static String cfgBandMac;

// ==========================================
// GF(2^163) B-163 ECDH (Huami 2021 Protocol)
// ==========================================
namespace B163 {
struct F { uint32_t w[6]; };
struct P { F x,y; bool infinity; };
static const F B={{0x4a3205fd,0x512f7874,0x1481eb10,0xb8c953ca,0x0a601907,0x00000002}};
static const P G={{{0xe8343e36,0xd4994637,0xa0991168,0x86a2d57e,0xf0eba162,0x00000003}},{{0x797324f1,0xb11c5c0c,0xa2cdd545,0x71a0094f,0xd51fbc6c,0}},false};
F zero(){F r={};return r;}
F one(){F r={};r.w[0]=1;return r;}
bool eq(F a,F b){uint32_t v=0;for(int i=0;i<6;i++)v|=a.w[i]^b.w[i];return v==0;}
bool fieldBit(F a,int j){return ((a.w[j/32]>>(j%32))&1)!=0;}
F add(F a,F b){for(int i=0;i<6;i++)a.w[i]^=b.w[i];return a;}
F mul(F a,F b){F r=zero();for(int i=0;i<163;i++){
 if(fieldBit(b,i))r=add(r,a);
 bool hi=fieldBit(a,162);
 uint32_t carry=0;
 for(int j=0;j<6;j++){uint32_t next=a.w[j]>>31;a.w[j]=(a.w[j]<<1)|carry;carry=next;}
 if(hi){a.w[0]^=0xC9;a.w[5]^=0x8;}
 }return r;}
struct Poly { uint32_t w[12]; };
static int degree(const Poly &a) {
  for(int i=11;i>=0;i--) if(a.w[i]) {
    return i*32+31-__builtin_clz(a.w[i]);
  }
  return -1;
}
static bool polyIsOne(const Poly &p) {
  if(p.w[0]!=1) return false;
  for(int i=1;i<12;i++) if(p.w[i]) return false;
  return true;
}
static void xorShift(Poly &a,const Poly &b,unsigned shift) {
  const unsigned ws=shift/32, bs=shift%32;
  for(unsigned i=0;i<12;i++) {
    unsigned dst=i+ws;
    if(dst>=12) break;
    a.w[dst]^=b.w[i]<<bs;
    if(bs && dst+1<12) a.w[dst+1]^=b.w[i]>>(32-bs);
  }
}
static bool polyBit(const Poly &p,int bitIndex) {
  return (p.w[bitIndex/32]>>(bitIndex%32))&1u;
}
static void flipPolyBit(Poly &p,int bitIndex){p.w[bitIndex/32]^=1u<<(bitIndex%32);}
F inv(F a){
 if(eq(a,zero()))return zero();
 Poly u={},v={},g1={},g2={};
 for(int i=0;i<6;i++) u.w[i]=a.w[i];
 flipPolyBit(v,163);flipPolyBit(v,7);flipPolyBit(v,6);flipPolyBit(v,3);flipPolyBit(v,0);
 g1.w[0]=1;
 for(int count=0;count<800 && !polyIsOne(u);count++) {
   int du=degree(u),dv=degree(v);
   if(du<0) return zero();
   if(du<dv){Poly t=u;u=v;v=t;t=g1;g1=g2;g2=t;du=degree(u);dv=degree(v);}
   const unsigned shift=(unsigned)(du-dv);
   xorShift(u,v,shift);xorShift(g1,g2,shift);
 }
 if(!polyIsOne(u))return zero();
 for(int k=383;k>=163;k--) if(polyBit(g1,k)) {
   flipPolyBit(g1,k);
   int j=k-163;
   flipPolyBit(g1,j+7);flipPolyBit(g1,j+6);
   flipPolyBit(g1,j+3);flipPolyBit(g1,j);
 }
 F out=zero();for(int i=0;i<6;i++)out.w[i]=g1.w[i];
 out.w[5]&=0x7u;return out;
}
bool inverseSelfTest(){
 F vals[3]={one(),B,G.x};
 for(int i=0;i<3;i++){
   F inverse=inv(vals[i]);
   if(!eq(mul(vals[i],inverse),one()))return false;
 }
 return true;
}
P inf(){P p={zero(),zero(),true};return p;}
P twice(P p){if(p.infinity||eq(p.x,zero()))return inf();
 F l=add(p.x,mul(p.y,inv(p.x)));
 F x=add(add(mul(l,l),l),one());
 F y=add(mul(p.x,p.x),mul(add(l,one()),x));
 return {x,y,false};}
P plus(P p,P q){if(p.infinity)return q;if(q.infinity)return p;
 if(eq(p.x,q.x)){if(eq(p.y,q.y))return twice(p);return inf();}
 F l=mul(add(p.y,q.y),inv(add(p.x,q.x)));
 F x=add(add(add(mul(l,l),l),p.x),add(q.x,one()));
 F y=add(add(mul(l,add(p.x,x)),x),p.y);
 return {x,y,false};}
P scale(P p,F k){P result=inf();for(int i=162;i>=0;i--){result=twice(result);if(fieldBit(k,i))result=plus(result,p);}return result;}
bool onCurve(P p){if(p.infinity)return false;F x2=mul(p.x,p.x);
 F lhs=add(mul(p.y,p.y),mul(p.x,p.y));
 F rhs=add(add(mul(x2,p.x),x2),B);return eq(lhs,rhs);}
F readLE(const uint8_t*b){F x=zero();for(int i=0;i<24;i++)x.w[i/4]|=((uint32_t)b[i])<<((i%4)*8);return x;}
void writeLE(F x,uint8_t*b){for(int i=0;i<24;i++)b[i]=(x.w[i/4]>>((i%4)*8))&255;}
bool shared(const uint8_t priv[24],const uint8_t peer[48],uint8_t out[48]){
 P q={readLE(peer),readLE(peer+24),false};
 if(!onCurve(q))return false;
 P r=scale(q,readLE(priv));if(r.infinity)return false;
 writeLE(r.x,out);writeLE(r.y,out+24);return true;
}
}

// ==========================================
// Mi Band 6 BLE State & Constants
// ==========================================
static const NimBLEUUID SVC((uint16_t)0xfee0);
static const NimBLEUUID AUTH_TX_UUID("00000016-0000-3512-2118-0009af100700");
static const NimBLEUUID AUTH_RX_UUID("00000017-0000-3512-2118-0009af100700");
static const NimBLEUUID LEGACY_AUTH_UUID("00000009-0000-3512-2118-0009af100700");
static NimBLEClient* client=nullptr;
static NimBLERemoteCharacteristic *tx=nullptr,*rx=nullptr,*bat=nullptr,*legacyAuth=nullptr;
static NimBLERemoteCharacteristic *hrMeasurement=nullptr,*hrControl=nullptr;
static bool hrSubscribed=false,hrStreaming=false,spo2Probe=false;
static uint32_t hrPackets=0,lastHrAt=0,spo2StartedAt=0;
static uint64_t hrUpdatedEpochMs=0;
static bool hrValidReported=false;
static uint32_t hrStartAt=0,hrRestartCount=0,hrStaleSince=0,lastStaleWarn=0,lastHrPingAt=0;
static int lastBatteryValue=-1;
static const uint32_t HR_STALE_MS=45000UL, HR_RESTART_COOLDOWN_MS=60000UL, HR_PING_INTERVAL_MS=12000UL;
static const uint8_t MAX_HR_RESTARTS=3;
static uint8_t hrRestartsInSession=0;
static int lastBpm=-1;
static bool hrSetupPending=false;

static bool autoEnabled=true,autoHrEnabled=true,manualDisconnect=false;
static uint32_t nextReconnectAt=0,reconnectFailures=0,authAttemptAt=0,lastHrRetryAt=0;
static uint32_t lastSpo2EventAt=0,spo2Events=0;
static bool spo2WatchActive=false;
static NimBLERemoteCharacteristic *spo2TraceA=nullptr,*spo2TraceB=nullptr;
static bool spo2TraceASub=false,spo2TraceBSub=false;
static uint32_t reconnectDelayMs(){uint32_t v=5000UL << (reconnectFailures<3?reconnectFailures:3); return v>30000UL?30000UL:v;}
static void scheduleRetry(){reconnectFailures++;nextReconnectAt=millis()+reconnectDelayMs(); Serial.printf("AUTO,RETRY_SCHEDULED,delay_ms=%lu,failures=%lu\n",(unsigned long)reconnectDelayMs(),(unsigned long)reconnectFailures);}

static bool authenticated=false,started=false;
static bool mtu23Mode=true;
static uint32_t sendDurationMs=0;
static bool autoScanDone=false;
static bool txCompleted=false;
static uint32_t txLastMs=0;
static uint32_t frameCount=0,rawRxCount=0,rxLastAt=0,legacyRxCount=0,legacyRxLastAt=0;
static uint32_t invalidFrames=0;
static uint32_t lastScan=0,lastBat=0,connectedAt=0;
static bool wasConnected=false;
static uint8_t privateKey[24],publicKey[48],authKey[16],sessionKey[16];
static bool haveAuthKey=false;
static bool authRxSubscribed=false,legacyRxSubscribed=false;
static uint8_t pending[256];static size_t received=0,expected=0;
static uint16_t endpoint=0;static uint8_t activeHandle=0;
static bool gotStart=false,gotChallenge=false;
static uint32_t peerKeyCount=0, aesResponseCount=0;
static bool rxFrameReady=false; static uint8_t nextChunk=0; static uint8_t lastRxHandle=0;
static uint32_t completedFrames=0;
static uint8_t bandChallenge[16],bandPub[48];
static String commandLine;

// ==========================================
// Wi-Fi / NTP / Async MQTT State
// ==========================================
static esp_mqtt_client_handle_t mqttClient = nullptr;
static String mqttClientId;
static String mqttDataTopic;
static String mqttStatusTopic;
static String mqttCmdTopic;
static String mqttLwtPayload;

static volatile bool wifiWasConnected = false;
static uint32_t lastWifiAttemptAt = 0;
static const uint32_t WIFI_RETRY_INTERVAL_MS = 10000UL;
static bool ntpConfigured = false;

static volatile bool mqttStarted = false;
static volatile bool mqttConnected = false;
static volatile bool mqttJustConnected = false;
static volatile bool mqttJustDisconnected = false;
static volatile bool mqttHadError = false;
static volatile bool pendingMqttCmdReady = false;
static char pendingMqttCmd[64] = {0};
static uint32_t mqttPublishedCount = 0;

// Forward declarations for sensors/BLE actions used by MQTT commands
void handleCommand(String s);
static void commandHeartRate(bool continuous, bool enabled);

// ==========================================
// Time & NVS Config Helpers
// ==========================================
static bool isTimeSynced() {
  return time(nullptr) > 1700000000L;
}

static uint64_t getTimestampMs() {
  if (isTimeSynced()) {
    struct timeval tv;
    gettimeofday(&tv, nullptr);
    return (uint64_t)tv.tv_sec * 1000ULL + (uint64_t)(tv.tv_usec / 1000);
  }
  return (uint64_t)millis();
}

static void loadConfig() {
  Preferences p;
  if (p.begin("c6cfg", true)) {
    cfgWifiSsid  = p.getString("ssid", DEFAULT_WIFI_SSID);
    cfgWifiPass  = p.getString("pass", DEFAULT_WIFI_PASS);
    cfgBrokerUri = p.getString("broker", DEFAULT_BROKER_URI);
    cfgDeviceId  = p.getString("devid", DEFAULT_DEVICE_ID);
    cfgBandMac   = p.getString("mac", DEFAULT_BAND_MAC);
    p.end();
  } else {
    cfgWifiSsid  = DEFAULT_WIFI_SSID;
    cfgWifiPass  = DEFAULT_WIFI_PASS;
    cfgBrokerUri = DEFAULT_BROKER_URI;
    cfgDeviceId  = DEFAULT_DEVICE_ID;
    cfgBandMac   = DEFAULT_BAND_MAC;
  }
  cfgBandMac.trim();
  cfgBandMac.toLowerCase();
  if (cfgWifiSsid.isEmpty()) cfgWifiSsid = DEFAULT_WIFI_SSID;
  if (cfgBrokerUri.isEmpty()) cfgBrokerUri = DEFAULT_BROKER_URI;
  if (cfgDeviceId.isEmpty()) cfgDeviceId = DEFAULT_DEVICE_ID;
  if (cfgBandMac.isEmpty()) cfgBandMac = DEFAULT_BAND_MAC;
}

static void saveConfigString(const char* key, const String& val) {
  Preferences p;
  if (p.begin("c6cfg", false)) {
    p.putString(key, val);
    p.end();
  }
}

static bool parseAndSaveAuthKeyHex(const String& rawInput) {
  String s = rawInput;
  s.trim();
  if (s.startsWith("0x") || s.startsWith("0X")) {
    s = s.substring(2);
  }
  String hexOnly;
  hexOnly.reserve(32);
  for (size_t i = 0; i < s.length(); i++) {
    char c = s[i];
    if (c == ' ' || c == ':' || c == '-' || c == '_') continue;
    if (!isxdigit((unsigned char)c)) return false;
    hexOnly += c;
  }
  if (hexOnly.length() != 32) return false;

  uint8_t keyBuf[16];
  for (int i = 0; i < 16; i++) {
    char tmp[3] = { hexOnly[i * 2], hexOnly[i * 2 + 1], '\0' };
    keyBuf[i] = (uint8_t)strtoul(tmp, nullptr, 16);
  }

  Preferences p;
  if (!p.begin("miband6", false)) return false;
  size_t written = p.putBytes("auth", keyBuf, 16);
  p.end();
  if (written != 16) return false;

  memcpy(authKey, keyBuf, 16);
  haveAuthKey = true;
  return true;
}

static void printConfig() {
  bool keyStored = false;
  {
    Preferences p;
    if (p.begin("miband6", true)) {
      keyStored = (p.getBytesLength("auth") == 16);
      p.end();
    }
  }
  Serial.printf("CFG,ssid=%s,broker=%s,device_id=%s,band_mac=%s,auth_key_stored=%d\n",
                cfgWifiSsid.c_str(), cfgBrokerUri.c_str(), cfgDeviceId.c_str(),
                cfgBandMac.c_str(), keyStored ? 1 : 0);
  Serial.printf("NET,wifi=%d,ip=%s,rssi=%d,mqtt=%d,pub=%lu,time_synced=%d\n",
                WiFi.status() == WL_CONNECTED ? 1 : 0,
                WiFi.status() == WL_CONNECTED ? WiFi.localIP().toString().c_str() : "0.0.0.0",
                WiFi.status() == WL_CONNECTED ? WiFi.RSSI() : 0,
                mqttConnected ? 1 : 0,
                (unsigned long)mqttPublishedCount,
                isTimeSynced() ? 1 : 0);
}

// ==========================================
// ESP-IDF Async MQTT Client Setup & Events
// ==========================================
static void mqttEventHandler(void* handler_args, esp_event_base_t base, int32_t event_id, void* event_data) {
  esp_mqtt_event_handle_t event = (esp_mqtt_event_handle_t)event_data;
  switch ((esp_mqtt_event_id_t)event_id) {
    case MQTT_EVENT_CONNECTED:
      mqttConnected = true;
      mqttJustConnected = true;
      break;
    case MQTT_EVENT_DISCONNECTED:
      mqttConnected = false;
      mqttJustDisconnected = true;
      break;
    case MQTT_EVENT_DATA:
      if (event && event->topic && event->data && event->topic_len > 0 && event->data_len > 0) {
        if ((size_t)event->topic_len == mqttCmdTopic.length() &&
            strncmp(event->topic, mqttCmdTopic.c_str(), event->topic_len) == 0 &&
            !pendingMqttCmdReady) {
          size_t copyLen = (size_t)event->data_len;
          if (copyLen >= sizeof(pendingMqttCmd)) copyLen = sizeof(pendingMqttCmd) - 1;
          memcpy(pendingMqttCmd, event->data, copyLen);
          pendingMqttCmd[copyLen] = '\0';
          pendingMqttCmdReady = true;
        }
      }
      break;
    case MQTT_EVENT_ERROR:
      mqttHadError = true;
      break;
    default:
      break;
  }
}

static void stopMqttClient() {
  if (mqttClient) {
    esp_mqtt_client_stop(mqttClient);
    esp_mqtt_client_destroy(mqttClient);
    mqttClient = nullptr;
  }
  mqttStarted = false;
  mqttConnected = false;
}

static void startMqttClient() {
  if (mqttStarted) return;

  mqttDataTopic   = "sensors/" + cfgDeviceId + "/data";
  mqttStatusTopic = "sensors/" + cfgDeviceId + "/status";
  mqttCmdTopic    = "sensors/" + cfgDeviceId + "/cmd";

  uint32_t randSuffix = esp_random() & 0xFFFFFF;
  char cidBuf[64];
  snprintf(cidBuf, sizeof(cidBuf), "C6_%s_%06lX", cfgDeviceId.c_str(), (unsigned long)randSuffix);
  mqttClientId = cidBuf;

  char lwtBuf[192];
  snprintf(lwtBuf, sizeof(lwtBuf),
           "{\"device_id\":\"%s\",\"source_type\":\"esp32_c6\",\"status\":\"OFFLINE\",\"reason\":\"unexpected_disconnect\"}",
           cfgDeviceId.c_str());
  mqttLwtPayload = lwtBuf;

  esp_mqtt_client_config_t mqtt_cfg = {};
  mqtt_cfg.broker.address.uri = cfgBrokerUri.c_str();
  mqtt_cfg.credentials.client_id = mqttClientId.c_str();
  mqtt_cfg.session.keepalive = 30;
  mqtt_cfg.session.last_will.topic = mqttStatusTopic.c_str();
  mqtt_cfg.session.last_will.msg = mqttLwtPayload.c_str();
  mqtt_cfg.session.last_will.msg_len = mqttLwtPayload.length();
  mqtt_cfg.session.last_will.qos = 1;
  mqtt_cfg.session.last_will.retain = 1;
  mqtt_cfg.network.reconnect_timeout_ms = 5000;
  mqtt_cfg.network.timeout_ms = 10000;
  mqtt_cfg.buffer.size = 1024;
  mqtt_cfg.buffer.out_size = 2048;

  mqttClient = esp_mqtt_client_init(&mqtt_cfg);
  if (!mqttClient) {
    Serial.println("MQTT,INIT_FAILED");
    return;
  }
  esp_mqtt_client_register_event(mqttClient, MQTT_EVENT_ANY, mqttEventHandler, nullptr);
  esp_err_t err = esp_mqtt_client_start(mqttClient);
  if (err != ESP_OK) {
    Serial.printf("MQTT,START_FAILED,err=%d\n", (int)err);
    esp_mqtt_client_destroy(mqttClient);
    mqttClient = nullptr;
    return;
  }
  mqttStarted = true;
  Serial.printf("MQTT,STARTED,uri=%s,topic=%s\n", cfgBrokerUri.c_str(), mqttDataTopic.c_str());
}

static void startWifiConnect() {
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  // Modem sleep is required on ESP32-C6 when Wi-Fi and BLE share the 2.4GHz radio.
  WiFi.setSleep(WIFI_PS_MIN_MODEM);
  WiFi.begin(cfgWifiSsid.c_str(), cfgWifiPass.c_str());
  lastWifiAttemptAt = millis();
  Serial.printf("WIFI,CONNECTING,ssid=%s\n", cfgWifiSsid.c_str());
}

static void networkLoop() {
  wl_status_t st = WiFi.status();
  bool nowConnected = (st == WL_CONNECTED);

  if (nowConnected && !wifiWasConnected) {
    wifiWasConnected = true;
    Serial.printf("WIFI,CONNECTED,ip=%s,rssi=%d\n", WiFi.localIP().toString().c_str(), WiFi.RSSI());
    if (!ntpConfigured) {
      configTime(0, 0, "pool.ntp.org", "time.google.com");
      ntpConfigured = true;
    }
    if (!mqttStarted) {
      startMqttClient();
    }
  } else if (!nowConnected && wifiWasConnected) {
    wifiWasConnected = false;
    mqttConnected = false;
    Serial.println("WIFI,DISCONNECTED");
  } else if (!nowConnected && (millis() - lastWifiAttemptAt >= WIFI_RETRY_INTERVAL_MS)) {
    lastWifiAttemptAt = millis();
    WiFi.disconnect(false);
    WiFi.begin(cfgWifiSsid.c_str(), cfgWifiPass.c_str());
    Serial.printf("WIFI,RETRY,ssid=%s\n", cfgWifiSsid.c_str());
  }

  if (mqttJustConnected) {
    mqttJustConnected = false;
    Serial.printf("MQTT,CONNECTED,client_id=%s\n", mqttClientId.c_str());
    if (mqttClient) {
      esp_mqtt_client_subscribe(mqttClient, mqttCmdTopic.c_str(), 1);
      char onlineBuf[256];
      uint64_t ts = getTimestampMs();
      snprintf(onlineBuf, sizeof(onlineBuf),
               "{\"device_id\":\"%s\",\"source_type\":\"esp32_c6\",\"status\":\"ONLINE\",\"fw\":\"%s\",\"ip\":\"%s\",\"rssi\":%d,\"timestamp\":%llu}",
               cfgDeviceId.c_str(), FW_VERSION,
               WiFi.localIP().toString().c_str(), WiFi.RSSI(),
               (unsigned long long)ts);
      esp_mqtt_client_publish(mqttClient, mqttStatusTopic.c_str(), onlineBuf, 0, 1, 1);
    }
  }

  if (mqttJustDisconnected) {
    mqttJustDisconnected = false;
    Serial.println("MQTT,DISCONNECTED");
  }

  if (mqttHadError) {
    mqttHadError = false;
    Serial.println("MQTT,ERROR");
  }

  if (pendingMqttCmdReady) {
    char cmdCopy[64];
    for (size_t i = 0; i < sizeof(cmdCopy); i++) {
      cmdCopy[i] = pendingMqttCmd[i];
    }
    cmdCopy[sizeof(cmdCopy) - 1] = '\0';
    pendingMqttCmdReady = false;
    String cmdStr(cmdCopy);
    cmdStr.trim();
    cmdStr.toUpperCase();
    Serial.printf("MQTT,CMD_RX,%s\n", cmdStr.c_str());
    if (cmdStr == "HRON") commandHeartRate(true, true);
    else if (cmdStr == "HROFF") commandHeartRate(true, false);
    else if (cmdStr == "PING" || cmdStr == "START" || cmdStr == "STOP" ||
             cmdStr == "RESET" || cmdStr == "ZERO" || cmdStr.startsWith("HEADING:")) {
      handleCommand(cmdStr);
    }
  }
}

// ==========================================
// BLE Auth & Heart Rate Handlers
// ==========================================
static void printBytes(const uint8_t* b,size_t len){
  for(size_t i=0;i<len;i++)Serial.printf("%02X",b[i]);
}

static bool getKey(){
 Preferences p;if(!p.begin("miband6",true))return false;
 bool ok=p.getBytesLength("auth")==16;
 if(ok)ok=p.getBytes("auth",authKey,16)==16;
 p.end();return ok;
}
static void forgetSecrets(){memset(privateKey,0,24);memset(sessionKey,0,16);memset(authKey,0,16);haveAuthKey=false;}

namespace AES128 {
static const uint8_t SBOX[256] = {
  0x63,0x7c,0x77,0x7b,0xf2,0x6b,0x6f,0xc5,0x30,0x01,0x67,0x2b,0xfe,0xd7,0xab,0x76,
  0xca,0x82,0xc9,0x7d,0xfa,0x59,0x47,0xf0,0xad,0xd4,0xa2,0xaf,0x9c,0xa4,0x72,0xc0,
  0xb7,0xfd,0x93,0x26,0x36,0x3f,0xf7,0xcc,0x34,0xa5,0xe5,0xf1,0x71,0xd8,0x31,0x15,
  0x04,0xc7,0x23,0xc3,0x18,0x96,0x05,0x9a,0x07,0x12,0x80,0xe2,0xeb,0x27,0xb2,0x75,
  0x09,0x83,0x2c,0x1a,0x1b,0x6e,0x5a,0xa0,0x52,0x3b,0xd6,0xb3,0x29,0xe3,0x2f,0x84,
  0x53,0xd1,0x00,0xed,0x20,0xfc,0xb1,0x5b,0x6a,0xcb,0xbe,0x39,0x4a,0x4c,0x58,0xcf,
  0xd0,0xef,0xaa,0xfb,0x43,0x4d,0x33,0x85,0x45,0xf9,0x02,0x7f,0x50,0x3c,0x9f,0xa8,
  0x51,0xa3,0x40,0x8f,0x92,0x9d,0x38,0xf5,0xbc,0xb6,0xda,0x21,0x10,0xff,0xf3,0xd2,
  0xcd,0x0c,0x13,0xec,0x5f,0x97,0x44,0x17,0xc4,0xa7,0x7e,0x3d,0x64,0x5d,0x19,0x73,
  0x60,0x81,0x4f,0xdc,0x22,0x2a,0x90,0x88,0x46,0xee,0xb8,0x14,0xde,0x5e,0x0b,0xdb,
  0xe0,0x32,0x3a,0x0a,0x49,0x06,0x24,0x5c,0xc2,0xd3,0xac,0x62,0x91,0x95,0xe4,0x79,
  0xe7,0xc8,0x37,0x6d,0x8d,0xd5,0x4e,0xa9,0x6c,0x56,0xf4,0xea,0x65,0x7a,0xae,0x08,
  0xba,0x78,0x25,0x2e,0x1c,0xa6,0xb4,0xc6,0xe8,0xdd,0x74,0x1f,0x4b,0xbd,0x8b,0x8a,
  0x70,0x3e,0xb5,0x66,0x48,0x03,0xf6,0x0e,0x61,0x35,0x57,0xb9,0x86,0xc1,0x1d,0x9e,
  0xe1,0xf8,0x98,0x11,0x69,0xd9,0x8e,0x94,0x9b,0x1e,0x87,0xe9,0xce,0x55,0x28,0xdf,
  0x8c,0xa1,0x89,0x0d,0xbf,0xe6,0x42,0x68,0x41,0x99,0x2d,0x0f,0xb0,0x54,0xbb,0x16
};
static const uint8_t RCON[10] = {0x01,0x02,0x04,0x08,0x10,0x20,0x40,0x80,0x1b,0x36};

static inline uint8_t xtime(uint8_t x) {
  return (uint8_t)((x << 1) ^ ((x & 0x80) ? 0x1B : 0x00));
}

static void expandKey(const uint8_t key[16], uint8_t rk[176]) {
  memcpy(rk, key, 16);
  for (int i = 4; i < 44; i++) {
    uint8_t t[4];
    memcpy(t, &rk[(i - 1) * 4], 4);
    if (i % 4 == 0) {
      uint8_t tmp = t[0];
      t[0] = SBOX[t[1]] ^ RCON[i / 4 - 1];
      t[1] = SBOX[t[2]];
      t[2] = SBOX[t[3]];
      t[3] = SBOX[tmp];
    }
    for (int j = 0; j < 4; j++) {
      rk[i * 4 + j] = rk[(i - 4) * 4 + j] ^ t[j];
    }
  }
}

static void addRoundKey(uint8_t s[16], const uint8_t* rk) {
  for (int i = 0; i < 16; i++) s[i] ^= rk[i];
}

static void subBytes(uint8_t s[16]) {
  for (int i = 0; i < 16; i++) s[i] = SBOX[s[i]];
}

static void shiftRows(uint8_t s[16]) {
  uint8_t t;
  // Row 1: shift left 1 (indices 1, 5, 9, 13)
  t = s[1]; s[1] = s[5]; s[5] = s[9]; s[9] = s[13]; s[13] = t;
  // Row 2: shift left 2 (indices 2, 6, 10, 14)
  t = s[2]; s[2] = s[10]; s[10] = t;
  t = s[6]; s[6] = s[14]; s[14] = t;
  // Row 3: shift left 3 (indices 3, 7, 11, 15)
  t = s[15]; s[15] = s[11]; s[11] = s[7]; s[7] = s[3]; s[3] = t;
}

static void mixColumns(uint8_t s[16]) {
  for (int c = 0; c < 4; c++) {
    uint8_t* col = &s[c * 4];
    uint8_t a0 = col[0], a1 = col[1], a2 = col[2], a3 = col[3];
    uint8_t t = a0 ^ a1 ^ a2 ^ a3;
    col[0] ^= t ^ xtime(a0 ^ a1);
    col[1] ^= t ^ xtime(a1 ^ a2);
    col[2] ^= t ^ xtime(a2 ^ a3);
    col[3] ^= t ^ xtime(a3 ^ a0);
  }
}

void encryptBlock(const uint8_t key[16], const uint8_t in[16], uint8_t out[16]) {
  uint8_t rk[176];
  uint8_t state[16];
  expandKey(key, rk);
  memcpy(state, in, 16);
  addRoundKey(state, rk);
  for (int round = 1; round <= 9; round++) {
    subBytes(state);
    shiftRows(state);
    mixColumns(state);
    addRoundKey(state, rk + round * 16);
  }
  subBytes(state);
  shiftRows(state);
  addRoundKey(state, rk + 160);
  memcpy(out, state, 16);
  memset(rk, 0, sizeof(rk));
  memset(state, 0, sizeof(state));
}

bool selfTest() {
  static const uint8_t k[16] = {
    0x00,0x01,0x02,0x03,0x04,0x05,0x06,0x07,0x08,0x09,0x0a,0x0b,0x0c,0x0d,0x0e,0x0f
  };
  static const uint8_t pt[16] = {
    0x00,0x11,0x22,0x33,0x44,0x55,0x66,0x77,0x88,0x99,0xaa,0xbb,0xcc,0xdd,0xee,0xff
  };
  static const uint8_t expected[16] = {
    0x69,0xc4,0xe0,0xd8,0x6a,0x7b,0x04,0x30,0xd8,0xcd,0xb7,0x80,0x70,0xb4,0xc5,0x5a
  };
  uint8_t ct[16];
  encryptBlock(k, pt, ct);
  return memcmp(ct, expected, 16) == 0;
}
}

static bool aesBlock(const uint8_t key[16],const uint8_t input[16],uint8_t out[16]){
 AES128::encryptBlock(key,input,out);
 return true;
}
static bool sendEndpoint(uint16_t ep,const uint8_t* data,size_t len){
 if(!client||!client->isConnected()||!tx||len>220){
   Serial.println("AUTH,TX_LINK_NOT_READY");return false;
 }
 uint16_t mtu=client->getMTU();
 if(mtu<23){Serial.println("AUTH,INVALID_MTU");return false;}
 static uint8_t handle=0;handle++;
 size_t pos=0;uint8_t index=0;
 Serial.printf("AUTH,TX_LINK,mtu=%u,endpoint=0x%04X,payload=%u\n",mtu,ep,(unsigned)len);
 while(pos<len){
   const size_t header=(index==0)?11:5;
   const size_t maxPayload=(size_t)mtu-3-header;
   if(!maxPayload){Serial.println("AUTH,INVALID_CHUNK_SIZE");return false;}
   const size_t count=min(len-pos,maxPayload);
   uint8_t packet[250]={0};
   bool last=(pos+count==len);
   packet[0]=0x03;
   packet[1]=(index==0?0x01:0x00)|(last?0x06:0x00);
   packet[2]=0;packet[3]=handle;packet[4]=index;
   if(index==0){
     uint32_t n=(uint32_t)len;
     packet[5]=n&255;packet[6]=(n>>8)&255;packet[7]=(n>>16)&255;packet[8]=(n>>24)&255;
     packet[9]=ep&255;packet[10]=ep>>8;
   }
   memcpy(packet+header,data+pos,count);
   Serial.printf("AUTH,TX_CHUNK,index=%u,flags=0x%02X,packet_len=%u,head=",index,packet[1],(unsigned)(header+count));
   printBytes(packet,header);Serial.println();
   if(!client->isConnected()) {Serial.printf("AUTH,TX_LOST_LINK,index=%u\n",index);return false;}
   if(!tx->writeValue(packet,header+count,false)){
      Serial.printf("AUTH,TX_FAILED,index=%u\n",index);return false;
   }
   pos+=count;index++;
   delay(60);
 }
 return true;
}
static bool beginAuth(){
 if(!haveAuthKey){Serial.println("AUTH,KEY_MISSING");return false;}
 esp_fill_random(privateKey,24);
 privateKey[20]&=0x07;
 privateKey[21]=0;privateKey[22]=0;privateKey[23]=0;
 B163::P p=B163::scale(B163::G,B163::readLE(privateKey));
 if(p.infinity||!B163::onCurve(p)){Serial.println("AUTH,KEYPAIR_FAILED");return false;}
 B163::writeLE(p.x,publicKey); B163::writeLE(p.y,publicKey+24);
 uint8_t msg[52]={0x04,0x02,0x00,0x02};memcpy(msg+4,publicKey,48);
 Serial.println("AUTH,SENDING_GADGETBRIDGE_FORMAT_PUBLIC_KEY");
 rawRxCount=0;legacyRxCount=0;frameCount=0;invalidFrames=0;rxLastAt=legacyRxLastAt=0;authenticated=false;gotChallenge=false;peerKeyCount=0;aesResponseCount=0;
 uint32_t sendAt=millis();
 bool ok=sendEndpoint(0x0082,msg,sizeof(msg));sendDurationMs=millis()-sendAt;txCompleted=ok;txLastMs=millis();
 Serial.printf("AUTH,TX_ELAPSED_MS=%lu\n",(unsigned long)sendDurationMs);
 Serial.println(ok?"AUTH,PUBLIC_KEY_WRITE_OK_NOT_ACCEPTANCE":"AUTH,PUBLIC_KEY_SEND_FAILED");
 return ok;
}
static void handlePayload(const uint8_t* payload,size_t len,uint16_t ep){
 frameCount++;
 Serial.printf("AUTH,FRAME_COMPLETE,count=%lu,endpoint=0x%04X,len=%u,opcode=0x%02X\n",
    (unsigned long)frameCount,ep,(unsigned)len,len?payload[0]:0);
 if(ep!=0x0082 || len<3){Serial.println("AUTH,UNEXPECTED_FRAME");return;}
 if(payload[0]==0x10 && payload[1]==0x04 && payload[2]==0x01){
   if(len!=67){Serial.printf("AUTH,PEER_FRAME_BAD_LENGTH,got=%u,need=67\n",(unsigned)len);return;}
   if(!started || !haveAuthKey){Serial.println("AUTH,UNEXPECTED_PEER_CHALLENGE");return;}
   memcpy(bandChallenge,payload+3,16);
   memcpy(bandPub,payload+19,48);
   peerKeyCount++;
   gotChallenge=true;
   Serial.println("AUTH,PEER_KEY_RECEIVED");
   return;
 }
 if(payload[0]==0x10 && payload[1]==0x05){
   Serial.printf("AUTH,BAND_RESULT,command=0x05,status=0x%02X\n",payload[2]);
   if(started && aesResponseCount>0 && payload[2]==0x01){
     authenticated=true;started=false;hrSetupPending=true;reconnectFailures=0;Serial.println("AUTH,SUCCESS_BAND_ACK");Serial.printf("VITAL,BLE,CONNECTED,%lu,AUTH_OK\n",(unsigned long)millis());
   }else{
     authenticated=false;started=false;Serial.println("AUTH,FAILED_OR_UNEXPECTED_ACK");
   }
   return;
 }
 Serial.printf("AUTH,UNHANDLED_RESPONSE,op=0x%02X,sub=0x%02X,status=0x%02X\n",payload[0],payload[1],payload[2]);
}
static void processPeerChallenge(){
 if(!gotChallenge)return;
 gotChallenge=false;
 if(!started || !haveAuthKey || !client || !client->isConnected())return;
 uint8_t sharedEC[48]={0};
 uint8_t localBandPub[48];memcpy(localBandPub,bandPub,48);
 uint8_t localNonce[16];memcpy(localNonce,bandChallenge,16);
 uint32_t t=millis();
 if(!B163::shared(privateKey,localBandPub,sharedEC)){
   Serial.println("AUTH,ECDH_INVALID_PEER_POINT");started=false;
   memset(sharedEC,0,sizeof(sharedEC));return;
 }
 Serial.printf("AUTH,ECDH_SUCCESS,elapsed_ms=%lu\n",(unsigned long)(millis()-t));
 for(int i=0;i<16;i++)sessionKey[i]=sharedEC[i+8]^authKey[i];
 uint8_t cmd[33]={0x05};
 bool ok1=aesBlock(authKey,localNonce,cmd+1);
 bool ok2=aesBlock(sessionKey,localNonce,cmd+17);
 memset(sharedEC,0,sizeof(sharedEC));
 memset(localBandPub,0,sizeof(localBandPub));
 memset(localNonce,0,sizeof(localNonce));
 if(!ok1 || !ok2){Serial.println("AUTH,AES_ENCRYPT_FAILED");started=false;memset(cmd,0,sizeof(cmd));return;}
 Serial.println("AUTH,AES_DUAL_RESPONSE_READY");
 bool live=client && client->isConnected() && tx;
 Serial.printf("AUTH,BEFORE_AES_TX,connected=%d,mtu=%u,elapsed_ms=%lu\n",live?1:0,
    live?(unsigned)client->getMTU():0U,(unsigned long)(millis()-t));
 if(!live){Serial.println("AUTH,LINK_LOST_BEFORE_AES_TX");started=false;memset(cmd,0,sizeof(cmd));return;}
 bool sent=sendEndpoint(0x0082,cmd,sizeof(cmd));
 memset(cmd,0,sizeof(cmd));
 if(sent){aesResponseCount++;Serial.println("AUTH,AES_RESPONSE_SENT_WAITING_BAND_ACK");connectedAt=millis();}
 else {Serial.println("AUTH,AES_RESPONSE_WRITE_FAILED");started=false;}
}
static void resetRxAssembly(){
 gotStart=false;received=expected=0;nextChunk=0;endpoint=0;
}
static void rxNotify(NimBLERemoteCharacteristic*,uint8_t* data,size_t n,bool){
 if(!n)return;
 rawRxCount++;rxLastAt=millis();
 if(n<5 || data[0]!=0x03){invalidFrames++;Serial.println("AUTH,RX_INVALID_HEADER");return;}
 uint8_t flags=data[1],handle=data[3],idx=data[4];
 const bool first=(flags&0x01)!=0, last=(flags&0x02)!=0;
 const size_t header=first?11:5;
 Serial.printf("AUTH,RX_CHUNK,flags=0x%02X,handle=%u,index=%u,packet_len=%u\n",flags,handle,idx,(unsigned)n);
 if(n<header){invalidFrames++;resetRxAssembly();Serial.println("AUTH,RX_INVALID_CHUNK_LENGTH");return;}
 if(first){
   if(rxFrameReady){Serial.println("AUTH,RX_FRAME_PENDING_DROPPED");invalidFrames++;rxFrameReady=false;}
   uint32_t total=(uint32_t)data[5]|((uint32_t)data[6]<<8)|((uint32_t)data[7]<<16)|((uint32_t)data[8]<<24);
   uint16_t ep=(uint16_t)data[9]|((uint16_t)data[10]<<8);
   resetRxAssembly();
   if(idx!=0||total==0||total>sizeof(pending)){
     invalidFrames++;Serial.printf("AUTH,RX_BAD_START,total=%lu,index=%u\n",(unsigned long)total,idx);return;
   }
   expected=(size_t)total;endpoint=ep;lastRxHandle=handle;nextChunk=0;gotStart=true;
   Serial.printf("AUTH,RX_FRAME_START,endpoint=0x%04X,expected=%u,handle=%u\n",endpoint,(unsigned)expected,handle);
 }
 if(!gotStart || handle!=lastRxHandle || idx!=nextChunk){
   invalidFrames++;Serial.printf("AUTH,RX_SEQUENCE_ERROR,expected_index=%u,got=%u\n",nextChunk,idx);
   resetRxAssembly();return;
 }
 size_t count=n-header;
 if(received+count>expected){
   invalidFrames++;Serial.println("AUTH,RX_OVERFLOW");resetRxAssembly();return;
 }
 memcpy(pending+received,data+header,count);received+=count;nextChunk++;
 Serial.printf("AUTH,RX_PROGRESS,received=%u,expected=%u,last=%d\n",(unsigned)received,(unsigned)expected,last?1:0);
 if(last){
   if(received==expected){
     gotStart=false;rxFrameReady=true;completedFrames++;
     Serial.println("AUTH,RX_ASSEMBLY_OK");
   }else{
     invalidFrames++;Serial.println("AUTH,RX_EARLY_END");resetRxAssembly();
   }
 }else if(received==expected){
   invalidFrames++;Serial.println("AUTH,RX_MISSING_END_FLAG");resetRxAssembly();
 }
}
static void hrNotify(NimBLERemoteCharacteristic*,uint8_t* data,size_t n,bool){
 if(n<2){Serial.println("HR,INVALID_PACKET");return;}
 int bpm=(data[0]&1)?(n>=3?(int)data[1]|((int)data[2]<<8):-1):(int)data[1];
 if(bpm<1 || bpm>240){Serial.printf("HR,INVALID_BPM=%d\n",bpm);return;}
 lastBpm=bpm;lastHrAt=millis();hrUpdatedEpochMs=getTimestampMs();hrValidReported=true;hrPackets++;hrRestartsInSession=0;hrStaleSince=0;
 Serial.printf("HR,bpm=%d,packets=%lu,source=0x2A37\n",bpm,(unsigned long)hrPackets);
 Serial.printf("VITAL,HR,%d,%lu,VALID\n",bpm,(unsigned long)lastHrAt);
}
static void setupHeartRate(){
 hrSetupPending=false;
 if(!authenticated || !client || !client->isConnected()){Serial.println("HR,AUTH_REQUIRED");return;}
 auto* svc=client->getService(NimBLEUUID((uint16_t)0x180d));
 hrMeasurement=svc?svc->getCharacteristic(NimBLEUUID((uint16_t)0x2a37)):nullptr;
 hrControl=svc?svc->getCharacteristic(NimBLEUUID((uint16_t)0x2a39)):nullptr;
 Serial.printf("HR,GATT,measurement=%d,control=%d\n",hrMeasurement?1:0,hrControl?1:0);
 hrSubscribed=hrMeasurement && hrMeasurement->canNotify() && hrMeasurement->subscribe(true,hrNotify,true);
 Serial.printf("HR,SUBSCRIBE=%d\n",hrSubscribed?1:0);
 if(hrSubscribed && autoHrEnabled){commandHeartRate(true,true); Serial.println("AUTO,HR_START_REQUESTED");}
}
static void commandHeartRate(bool continuous,bool enabled){
 if(!authenticated){Serial.println("HR,AUTH_REQUIRED");return;}
 if(!hrControl){Serial.println("HR,CONTROL_NOT_READY");return;}
 bool ok = false;
 if (continuous && enabled) {
   uint8_t stopCont[]    = {0x15, 0x01, 0x00};
   uint8_t stopManual[]  = {0x15, 0x02, 0x00};
   uint8_t startCont[]   = {0x15, 0x01, 0x01};
   uint8_t startManual[] = {0x15, 0x02, 0x01};
   hrControl->writeValue(stopCont, sizeof(stopCont), true);
   delay(30);
   hrControl->writeValue(stopManual, sizeof(stopManual), true);
   delay(30);
   bool okCont = hrControl->writeValue(startCont, sizeof(startCont), true);
   delay(30);
   bool okManual = hrControl->writeValue(startManual, sizeof(startManual), true);
   ok = okCont || okManual;
   if (ok) {
     hrStreaming = true;
     hrStartAt = millis();
     lastHrPingAt = millis();
   }
 } else if (continuous && !enabled) {
   uint8_t stopCont[]   = {0x15, 0x01, 0x00};
   uint8_t stopManual[] = {0x15, 0x02, 0x00};
   bool ok1 = hrControl->writeValue(stopCont, sizeof(stopCont), true);
   delay(30);
   bool ok2 = hrControl->writeValue(stopManual, sizeof(stopManual), true);
   ok = ok1 || ok2;
   if (ok) {
     hrStreaming = false;
     hrStartAt = 0;
   }
 } else {
   uint8_t manualCmd[] = {0x15, 0x02, (uint8_t)(enabled ? 1 : 0)};
   ok = hrControl->writeValue(manualCmd, sizeof(manualCmd), true);
 }
 Serial.printf("HR,CONTROL,mode=%s,enabled=%d,write=%d\n",continuous?"continuous":"manual",enabled?1:0,ok?1:0);
}
static void spo2TraceNotify(NimBLERemoteCharacteristic* ch,uint8_t* data,size_t n,bool){
 if(!spo2WatchActive)return;
 spo2Events++;lastSpo2EventAt=millis();
 Serial.printf("SPO2,RAW_EVENT,uuid=%s,len=%u,head=",ch?ch->getUUID().toString().c_str():"unknown",(unsigned)n);
 for(size_t i=0;i<n && i<8;i++)Serial.printf("%02X",data[i]);
 Serial.println(",UNVERIFIED_DO_NOT_TREAT_AS_PERCENT");
}
static void startSpo2Watch(){
 if(!authenticated||!client||!client->isConnected()){Serial.println("SPO2,AUTH_REQUIRED");return;}
 auto* svc=client->getService(NimBLEUUID((uint16_t)0xfee0));
 if(!svc){Serial.println("SPO2,FEE0_MISSING");return;}
 spo2TraceA=svc->getCharacteristic(NimBLEUUID("00000010-0000-3512-2118-0009af100700"));
 spo2TraceB=svc->getCharacteristic(NimBLEUUID("00000005-0000-3512-2118-0009af100700"));
 spo2WatchActive=true;spo2Events=0;lastSpo2EventAt=0;
 spo2TraceASub=spo2TraceA&&spo2TraceA->canNotify()&&spo2TraceA->subscribe(true,spo2TraceNotify,true);
 spo2TraceBSub=spo2TraceB&&spo2TraceB->canNotify()&&spo2TraceB->subscribe(true,spo2TraceNotify,true);
 Serial.printf("SPO2,PASSIVE_WATCH,characteristic10=%d,characteristic05=%d,VERIFIED_DECODE=0\n",spo2TraceASub?1:0,spo2TraceBSub?1:0);
 Serial.println("SPO2,REMOTE_START_NOT_VERIFIED;MONITOR_ONLY");
}
static void legacyNotify(NimBLERemoteCharacteristic*,uint8_t* data,size_t n,bool){
 legacyRxCount++;legacyRxLastAt=millis();
 Serial.printf("AUTH,LEGACY_RX,count=%lu,len=%u,head=",(unsigned long)legacyRxCount,(unsigned)n);
 for(size_t i=0;i<n && i<6;i++)Serial.printf("%02X",data[i]);
 Serial.println();
}
static void readBattery(){
 if(!bat||!client||!client->isConnected())return;
 NimBLEAttValue v=bat->readValue();
 if(v.size()==1){int pct=(uint8_t)v[0];if(lastBatteryValue!=pct){Serial.printf("BATTERY,pct=%d\n",pct);lastBatteryValue=pct;Serial.printf("VITAL,BATTERY,%d,%lu,VALID\n",pct,(unsigned long)millis());}}
}
static void connectBand(){
 Serial.printf("BLE,SCAN_START,target=%s\n",cfgBandMac.c_str());autoScanDone=true;
 NimBLEScan* scan=NimBLEDevice::getScan();scan->setActiveScan(true);
 NimBLEScanResults results=scan->getResults(2500,false);
 NimBLEAddress address;bool found=false;
 for(int i=0;i<results.getCount();i++){
  auto* device=results.getDevice(i);if(!device)continue;
  String mac(device->getAddress().toString().c_str());mac.toLowerCase();
  if(mac==cfgBandMac){address=device->getAddress();found=true;Serial.printf("BLE,BAND_FOUND,rssi=%d\n",device->getRSSI());break;}
 }
  if(!found){
    int total=results.getCount();
    Serial.printf("BLE,NOT_FOUND,scanned=%d\n",total);
    int printed=0;
    for(int pass=0;pass<2 && printed<8;pass++){
      for(int i=0;i<total && printed<8;i++){
        auto* d=results.getDevice(i);if(!d)continue;
        std::string nm=d->getName();
        bool hasName=!nm.empty();
        if((pass==0 && !hasName) || (pass==1 && hasName)) continue;
        Serial.printf("BLE,SEEN,mac=%s,rssi=%d,name=%s\n",
                      d->getAddress().toString().c_str(), d->getRSSI(),
                      hasName ? nm.c_str() : "(none)");
        printed++;
      }
    }
    scan->clearResults();
    scheduleRetry();
    return;
  }
  scan->clearResults();
 if(!client)client=NimBLEDevice::createClient();
 NimBLEDevice::setMTU(mtu23Mode?23:247);
 Serial.printf("BLE,MTU_REQUEST=%u\n",mtu23Mode?23U:247U);
 Serial.println("BLE,CONNECTING");
 if(!client->connect(address)){Serial.println("BLE,CONNECT_FAILED");scheduleRetry();return;}
 Serial.printf("BLE,CONNECTED,mtu=%u\n",(unsigned)client->getMTU());Serial.printf("VITAL,BLE,CONNECTED,%lu,AUTH_PENDING\n",(unsigned long)millis());wasConnected=true;reconnectFailures=0;nextReconnectAt=0;authAttemptAt=0;authenticated=false;hrSubscribed=false;hrStreaming=false;hrSetupPending=false;hrStartAt=lastHrAt=lastHrPingAt=0;hrUpdatedEpochMs=0;hrRestartsInSession=0;lastHrRetryAt=0;hrStaleSince=0;lastBatteryValue=-1;hrMeasurement=hrControl=nullptr;gotStart=false;rxFrameReady=false;expected=received=0;
 auto* batterySvc=client->getService(NimBLEUUID((uint16_t)0x180f));
 bat=batterySvc?batterySvc->getCharacteristic(NimBLEUUID((uint16_t)0x2a19)):nullptr;
 readBattery();
 auto* svc=client->getService(SVC);
 tx=svc?svc->getCharacteristic(AUTH_TX_UUID):nullptr;rx=svc?svc->getCharacteristic(AUTH_RX_UUID):nullptr;
 if(!tx||!rx){Serial.println("AUTH,CHANNEL_MISSING");return;}
 auto* fee1=client->getService(NimBLEUUID((uint16_t)0xfee1));
 legacyAuth=fee1?fee1->getCharacteristic(LEGACY_AUTH_UUID):nullptr;
 legacyRxSubscribed=legacyAuth&&legacyAuth->canNotify()&&legacyAuth->subscribe(true,legacyNotify,true);
 Serial.printf("AUTH,LEGACY_MONITOR,found=%d,subscribed=%d\n",legacyAuth?1:0,legacyRxSubscribed?1:0);
 bool sub=rx->canNotify()&&rx->subscribe(true,rxNotify,true);authRxSubscribed=sub;
 Serial.printf("AUTH,RX_SUBSCRIBE=%d\n",sub?1:0);
 if(!sub)return;
 Serial.printf("AUTH,INITIALIZATION_ORDER,mtu=%u,legacy_sub=%d,new_sub=%d\n",(unsigned)client->getMTU(),legacyRxSubscribed?1:0,authRxSubscribed?1:0);
 haveAuthKey=getKey();Serial.printf("AUTH,KEY_STORED=%d\n",haveAuthKey?1:0);
 Serial.println("AUTH,READY_AUTO_AUTH_WHEN_KEY_STORED");
 connectedAt=millis();
}

// ==========================================
// ZUPT / IMU / Barometer + MQTT Publish
// ==========================================
Adafruit_LSM6DS33 imu;
Adafruit_BMP3XX bmp;
bool imuOK=false,bmpOK=false,running=false,calibrating=false;
const float G=9.80665f, RAD=0.01745329252f;
const uint32_t PERIOD_US=10000; // 100 Hz
uint32_t nextUs=0,seq=0,lastSend=0;
float gyroBias[3]={0},gyroAvg[3]={0},accNorm0=G,accNormAvg=G;
float roll=0,pitch=0,yaw=0,headingOffset=0;
float vx=0,vy=0,x=0,y=0,z=0;
float p0=0,pFiltered=0,temp=0,pressure=0;
float accSmooth=0,gyroSmooth=0,activity=0;
int stationary=1,stationaryCount=0,movingCount=0;
uint32_t lastUpdateUs=0;
uint32_t badSamples=0;
uint32_t gapSamples=0,imuSamples=0,lastPerfAt=0,lastPerfSamples=0;
bool altitudeRefReady=false;uint16_t altitudeWarmup=0;
float altitudeSeedSum=0;
const uint16_t ALTITUDE_WARMUP_READS=15; // 1.5 s after calibration at 10 Hz
float lastAx=0,lastAy=0,lastAz=0,lastGx=0,lastGy=0,lastGz=0;
uint8_t repeatedMoving=0;
int errorCode=0;

void status(const char *s){Serial.print("STATUS,");Serial.println(s);}
float wrap360(float v){while(v<0)v+=360;while(v>=360)v-=360;return v;}
void resetMotion(){x=y=z=vx=vy=0;seq=0;stationary=1;stationaryCount=movingCount=0;accSmooth=0;gyroSmooth=0;accNormAvg=accNorm0;gyroAvg[0]=gyroAvg[1]=gyroAvg[2]=0;lastUpdateUs=0;repeatedMoving=0;errorCode=0;}

void calibrate(){
  running=false; calibrating=true; status("CAL_START");
  float gs[3]={0},as=0,rs=0,ps=0,pp=0;int n=0,np=0;
  uint32_t start=millis();
  while(millis()-start<3000){
    sensors_event_t a,g,t;
    if(imuOK){
      if(!imu.getEvent(&a,&g,&t)){delay(10);continue;}
      gs[0]+=g.gyro.x;gs[1]+=g.gyro.y;gs[2]+=g.gyro.z;
      float ax=a.acceleration.x,ay=a.acceleration.y,az=a.acceleration.z;
      as+=sqrtf(ax*ax+ay*ay+az*az);
      rs+=atan2f(ay,az);
      ps+=atan2f(-ax,sqrtf(ay*ay+az*az));n++;
    }
    if(bmpOK && bmp.performReading()){pp+=bmp.pressure/100.0f;np++;}
    delay(10);
  }
  if(n){for(int i=0;i<3;i++)gyroBias[i]=gs[i]/n;accNorm0=as/n;roll=atan2f(sinf(rs/n),cosf(rs/n));pitch=ps/n;}
  if(np){p0=pp/np;pFiltered=p0;}
  resetMotion();yaw=0;altitudeRefReady=false;altitudeWarmup=0;altitudeSeedSum=0;calibrating=false;running=imuOK;
  status("CAL_DONE");
}
void handleCommand(String s){
  s.trim();s.toUpperCase();
  if(s=="PING"){status("PONG");return;}
  if(s.startsWith("HEADING:")){headingOffset=wrap360(s.substring(8).toFloat());return;}
  if(s=="STOP"){running=false;status("STOPPED");return;}
  if(s=="RESET"||s=="START"){calibrate();return;}
  if(s=="ZERO"){resetMotion();if(pFiltered>0){p0=pFiltered;altitudeRefReady=true;}status("ZEROED");return;}
}
static void i2cBusRecover(int sda, int scl) {
  pinMode(sda, INPUT_PULLUP);
  pinMode(scl, INPUT_PULLUP);
  delay(5);
  Serial.printf("I2C,LINE_STATE,sda%d=%d,scl%d=%d\n", sda, digitalRead(sda), scl, digitalRead(scl));

  // Clock SCL 9 times to release any slave stuck holding SDA low after reset
  for (int i = 0; i < 9; i++) {
    pinMode(scl, OUTPUT);
    digitalWrite(scl, LOW);
    delayMicroseconds(10);
    pinMode(scl, INPUT_PULLUP);
    delayMicroseconds(10);
  }
  // Generate STOP condition
  pinMode(sda, OUTPUT);
  digitalWrite(sda, LOW);
  delayMicroseconds(10);
  pinMode(scl, INPUT_PULLUP);
  delayMicroseconds(10);
  pinMode(sda, INPUT_PULLUP);
  delayMicroseconds(10);
}

void sensorSetup(){
  status(FW_VERSION);
  i2cBusRecover(22, 23);
  const int candidates[][2] = {
    {22, 23}, {23, 22},
    {SDA, SCL},
    {6, 7}, {4, 5},
    {18, 19}, {20, 21}, {21, 22}
  };
  const int numCandidates = sizeof(candidates) / sizeof(candidates[0]);
  bool i2cStarted = false;
  int detectedSda = 22, detectedScl = 23;
  bool foundAnyBus = false;

  for (int c = 0; c < numCandidates; c++) {
    int sda = candidates[c][0];
    int scl = candidates[c][1];
    if (sda == 12 || sda == 13 || scl == 12 || scl == 13) continue;

    if (i2cStarted) Wire.end();
    Wire.setPins(sda, scl);
    Wire.begin();
    Wire.setClock(100000);
    i2cStarted = true;
    delay(15);

    bool hasImuOrBmp = false;
    int count = 0;
    for (uint8_t addr = 0x08; addr <= 0x77; addr++) {
      Wire.beginTransmission(addr);
      if (Wire.endTransmission() == 0) {
        count++;
        if (addr == 0x6A || addr == 0x77) hasImuOrBmp = true;
      }
    }
    if (hasImuOrBmp || count > 0) {
      detectedSda = sda;
      detectedScl = scl;
      foundAnyBus = true;
      Serial.printf("I2C,FOUND,sda=%d,scl=%d,addrs=", sda, scl);
      for (uint8_t addr = 0x08; addr <= 0x77; addr++) {
        Wire.beginTransmission(addr);
        if (Wire.endTransmission() == 0) Serial.printf("0x%02X ", addr);
      }
      Serial.println();
      break;
    }
  }

  if (!foundAnyBus) {
    if (i2cStarted) Wire.end();
    Wire.setPins(22, 23);
    Wire.begin();
    Wire.setClock(100000);
    Serial.println("I2C,SCAN=NONE");
  } else {
    Serial.printf("STATUS,I2C_SDA%d_SCL%d\n", detectedSda, detectedScl);
  }

  for(int attempt=0;attempt<3 && !imuOK;attempt++){
    imuOK=imu.begin_I2C(0x6A, &Wire);
    if(!imuOK)delay(200);
  }
  for(int attempt=0;attempt<3 && !bmpOK;attempt++){
    bmpOK=bmp.begin_I2C(0x77, &Wire);
    if(!bmpOK)delay(200);
  }
  if(imuOK){imu.setAccelRange(LSM6DS_ACCEL_RANGE_4_G);imu.setGyroRange(LSM6DS_GYRO_RANGE_500_DPS);imu.setAccelDataRate(LSM6DS_RATE_104_HZ);imu.setGyroDataRate(LSM6DS_RATE_104_HZ);}
  if(bmpOK){bmp.setTemperatureOversampling(BMP3_OVERSAMPLING_2X);bmp.setPressureOversampling(BMP3_OVERSAMPLING_8X);bmp.setIIRFilterCoeff(BMP3_IIR_FILTER_COEFF_7);bmp.setOutputDataRate(BMP3_ODR_50_HZ);}
  status("C6_READY");
  if(!imuOK)status("ERROR_LSM6DS3");
  if(!bmpOK)status("ERROR_BMP388");
  if(imuOK)calibrate();
  nextUs=micros();
}

struct TelemetrySnapshot {
  uint32_t seq;
  uint32_t uptimeMs;
  uint64_t tsMs;
  bool timeSynced;
  float ax, ay, az;
  float gx, gy, gz;
  float rollDeg, pitchDeg, hdgDeg;
  float pressure, temp, relAlt;
  bool refReady;
  float x, y, z, vx, vy;
  int stationary;
  int errorCode;
  int hrBpm;
  bool hrFresh;
  uint8_t hrStatusCode; // 0=UNAVAILABLE, 1=STALE, 2=VALID
  uint64_t hrUpdatedEpochMs;
  uint32_t hrAgeMs;
  int batteryPct;
  bool bleConn;
  uint8_t bleAuthCode; // 0=NO_DATA, 1=AUTH_PENDING, 2=AUTH_OK
};

static QueueHandle_t telemetryQueue = nullptr;
static TaskHandle_t mqttPubTaskHandle = nullptr;

static inline bool serialReadyForLog() {
  return (bool)Serial && (Serial.availableForWrite() >= 64);
}

static void mqttPublishTask(void* param) {
  (void)param;
  TelemetrySnapshot snap;
  char jsonBuf[1024];
  while (true) {
    if (xQueueReceive(telemetryQueue, &snap, pdMS_TO_TICKS(200)) == pdTRUE) {
      esp_mqtt_client_handle_t c = mqttClient;
      if (!c || !mqttConnected) continue;

      const char* hrStatusStr = (snap.hrStatusCode == 2) ? "VALID" :
                                (snap.hrStatusCode == 1 ? "STALE" : "UNAVAILABLE");
      const char* bleAuthStr = (snap.bleAuthCode == 2) ? "AUTH_OK" :
                               (snap.bleAuthCode == 1 ? "AUTH_PENDING" : "NO_DATA");

      int len = snprintf(
        jsonBuf, sizeof(jsonBuf),
        "{\"device_id\":\"%s\",\"source_type\":\"esp32_c6\",\"seq\":%lu,\"timestamp\":%llu,\"uptime_ms\":%lu,\"time_synced\":%s,"
        "\"gps\":{\"lat\":0.0,\"lng\":0.0,\"alt\":0.0,\"accuracy\":0.0,\"is_valid\":false},"
        "\"imu\":{\"accel\":{\"x\":%.4f,\"y\":%.4f,\"z\":%.4f},\"gyro\":{\"x\":%.5f,\"y\":%.5f,\"z\":%.5f},\"roll\":%.2f,\"pitch\":%.2f,\"yaw\":%.2f},"
        "\"barometer\":{\"pressure\":%.3f,\"temperature\":%.2f,\"rel_altitude\":%.3f,\"ref_ready\":%s},"
        "\"zupt\":{\"x\":%.3f,\"y\":%.3f,\"z\":%.3f,\"vx\":%.3f,\"vy\":%.3f,\"stationary\":%d,\"error_code\":%d},"
        "\"heart_rate\":{\"bpm\":%d,\"is_valid\":%s,\"status\":\"%s\",\"updated_at\":%llu,\"age_ms\":%lu,\"source\":\"MiBand6\"},"
        "\"vital\":{\"battery_pct\":%d,\"ble_connected\":%s,\"ble_auth\":\"%s\"}}",
        cfgDeviceId.c_str(), (unsigned long)snap.seq, (unsigned long long)snap.tsMs, (unsigned long)snap.uptimeMs,
        snap.timeSynced ? "true" : "false",
        snap.ax, snap.ay, snap.az, snap.gx, snap.gy, snap.gz, snap.rollDeg, snap.pitchDeg, snap.hdgDeg,
        snap.pressure, snap.temp, snap.relAlt, snap.refReady ? "true" : "false",
        snap.x, snap.y, snap.z, snap.vx, snap.vy, snap.stationary, snap.errorCode,
        snap.hrBpm, snap.hrFresh ? "true" : "false", hrStatusStr,
        (unsigned long long)snap.hrUpdatedEpochMs, (unsigned long)snap.hrAgeMs,
        snap.batteryPct, snap.bleConn ? "true" : "false", bleAuthStr
      );

      if (len > 0 && len < (int)sizeof(jsonBuf)) {
        int msgId = esp_mqtt_client_publish(c, mqttDataTopic.c_str(), jsonBuf, len, 0, 0);
        if (msgId >= 0) {
          mqttPublishedCount++;
        }
      }
    }
  }
}

static void publishTelemetryMqtt(
  uint32_t pktSeq, uint32_t uptimeMs,
  float ax, float ay, float az,
  float gx, float gy, float gz,
  float rollDeg, float pitchDeg, float hdgDeg
) {
  if (!telemetryQueue || !mqttConnected) return;

  bool bleConn = (client && client->isConnected());
  uint32_t nowMs = millis();
  uint32_t hrAgeMs = lastHrAt ? (nowMs - lastHrAt) : 0UL;
  bool hrFresh = bleConn && authenticated && hrValidReported && (lastHrAt > 0) && (hrAgeMs <= HR_STALE_MS) && (lastBpm > 0);

  TelemetrySnapshot snap;
  snap.seq = pktSeq;
  snap.uptimeMs = uptimeMs;
  snap.tsMs = getTimestampMs();
  snap.timeSynced = isTimeSynced();
  snap.ax = ax; snap.ay = ay; snap.az = az;
  snap.gx = gx; snap.gy = gy; snap.gz = gz;
  snap.rollDeg = rollDeg; snap.pitchDeg = pitchDeg; snap.hdgDeg = hdgDeg;
  snap.pressure = pressure; snap.temp = temp; snap.relAlt = z; snap.refReady = altitudeRefReady;
  snap.x = x; snap.y = y; snap.z = z; snap.vx = vx; snap.vy = vy;
  snap.stationary = stationary; snap.errorCode = errorCode;
  snap.hrBpm = hrFresh ? lastBpm : 0;
  snap.hrFresh = hrFresh;
  snap.hrStatusCode = hrFresh ? 2 : ((bleConn && authenticated) ? 1 : 0);
  snap.hrUpdatedEpochMs = hrUpdatedEpochMs;
  snap.hrAgeMs = hrAgeMs;
  snap.batteryPct = lastBatteryValue;
  snap.bleConn = bleConn;
  snap.bleAuthCode = authenticated ? 2 : (bleConn ? 1 : 0);

  // 1-slot overwrite queue: non-blocking and drops stale frames if Wi-Fi momentarily pauses.
  xQueueOverwrite(telemetryQueue, &snap);
}

void sensorLoop(){
  if(!running)return;
  uint32_t now=micros();
  if((int32_t)(now-nextUs)<0)return;
  nextUs+=PERIOD_US;
  if((int32_t)(now-nextUs)>PERIOD_US*3)nextUs=now+PERIOD_US;
  float dt=lastUpdateUs?((uint32_t)(now-lastUpdateUs))*1e-6f:0.01f;
  lastUpdateUs=now;
  bool gap=(dt<0.002f||dt>0.035f);
  if(gap)dt=0.01f;
  sensors_event_t a,g,t;
  if(!imu.getEvent(&a,&g,&t)){
    badSamples++;errorCode=1;vx=vy=0;stationary=1;
    if(badSamples%20==1)status("IMU_READ_ERROR");
    return;
  }
  float ax=a.acceleration.x,ay=a.acceleration.y,az=a.acceleration.z;
  float gx=g.gyro.x-gyroBias[0],gy=g.gyro.y-gyroBias[1],gz=g.gyro.z-gyroBias[2];
  float an=sqrtf(ax*ax+ay*ay+az*az),gn=sqrtf(gx*gx+gy*gy+gz*gz);
  if(!isfinite(an)||!isfinite(gn)||an<4.0f||an>35.0f||gn>25.0f){
    badSamples++;errorCode=2;vx=vy=0;stationary=1;
    if(badSamples%20==1)status("IMU_INVALID_SAMPLE");
    return;
  }
  bool identical=(ax==lastAx&&ay==lastAy&&az==lastAz&&gx==lastGx&&gy==lastGy&&gz==lastGz);
  float accStep=(seq>0)?(fabsf(ax-lastAx)+fabsf(ay-lastAy)+fabsf(az-lastAz)):0.0f;
  lastAx=ax;lastAy=ay;lastAz=az;lastGx=gx;lastGy=gy;lastGz=gz;
  if(!stationary&&identical){if(repeatedMoving<255)repeatedMoving++;}else repeatedMoving=0;
  bool stale=(repeatedMoving>=3);
  if(stale||gap){
    if(gap)gapSamples++;
    errorCode=stale?3:4;
    vx=vy=0;stationary=1;stationaryCount=movingCount=0;
    if(stale&&badSamples++%20==0)status("IMU_STALE_FRAME");
    if(gap&&badSamples++%20==0)status("SAMPLE_GAP");
    return;
  }
  errorCode=0;imuSamples++;
  // High-pass acceleration & gyro variation: immune to static gravity offset and gyro bias deadlock.
  accNormAvg=0.92f*accNormAvg+0.08f*an;
  float accDyn=fmaxf(fabsf(an-accNormAvg), accStep*0.5f);
  accSmooth=0.85f*accSmooth+0.15f*accDyn;

  gyroAvg[0]=0.90f*gyroAvg[0]+0.10f*gx;
  gyroAvg[1]=0.90f*gyroAvg[1]+0.10f*gy;
  gyroAvg[2]=0.90f*gyroAvg[2]+0.10f*gz;
  float gyroDyn=fabsf(gx-gyroAvg[0])+fabsf(gy-gyroAvg[1])+fabsf(gz-gyroAvg[2]);
  gyroSmooth=0.85f*gyroSmooth+0.15f*gyroDyn;

  bool quiet=(accSmooth<0.25f && gyroSmooth<0.15f);
  if(quiet){stationaryCount++;movingCount=0;}else{movingCount++;stationaryCount=0;}
  if(stationaryCount>=12)stationary=1;
  if(movingCount>=4)stationary=0;

  float rollA=atan2f(ay,az),pitchA=atan2f(-ax,sqrtf(ay*ay+az*az));
  roll+=gx*dt;pitch+=gy*dt;
  float tiltAlpha=stationary?0.05f:0.001f;
  roll+=tiltAlpha*atan2f(sinf(rollA-roll),cosf(rollA-roll));
  pitch+=tiltAlpha*atan2f(sinf(pitchA-pitch),cosf(pitchA-pitch));
  roll=atan2f(sinf(roll),cosf(roll));
  pitch=atan2f(sinf(pitch),cosf(pitch));
  if(!stationary){
    yaw+=gz*dt;
  }
  float cr=cosf(roll),sr=sinf(roll),cp=cosf(pitch),sp=sinf(pitch),cy=cosf(yaw),sy=sinf(yaw);
  float nx=(cy*cp)*ax+(cy*sp*sr-sy*cr)*ay+(cy*sp*cr+sy*sr)*az;
  float ny=(sy*cp)*ax+(sy*sp*sr+cy*cr)*ay+(sy*sp*cr-cy*sr)*az;

  if(stationary){
    vx=0;vy=0;
    accNorm0=0.99f*accNorm0+0.01f*an;
    for(int i=0;i<3;i++){
      float raw=i==0?g.gyro.x:(i==1?g.gyro.y:g.gyro.z);
      gyroBias[i]=0.95f*gyroBias[i]+0.05f*raw;
    }
  }else{
    float lx=nx,ly=ny;
    if(fabsf(lx)<0.12f)lx=0;
    if(fabsf(ly)<0.12f)ly=0;
    vx+=lx*dt;vy+=ly*dt;
    if(lx==0 && ly==0){vx*=0.995f;vy*=0.995f;}
    float speed=hypotf(vx,vy);
    if(speed>3.5f){vx*=3.5f/speed;vy*=3.5f/speed;}
    x+=vx*dt;y+=vy*dt;
  }
  if(bmpOK && (seq%10==0) && bmp.performReading()){
    pressure=bmp.pressure/100.0f;temp=bmp.temperature;
    if(pFiltered<=0)pFiltered=pressure;
    pFiltered=0.97f*pFiltered+0.03f*pressure;
    if(!altitudeRefReady){
      altitudeSeedSum+=pFiltered;altitudeWarmup++;
      if(altitudeWarmup>=ALTITUDE_WARMUP_READS){
        p0=altitudeSeedSum/altitudeWarmup;altitudeRefReady=true;z=0;
        Serial.printf("ALT,REFERENCE_READY,p0_hpa=%.3f,warmup=%u\n",p0,(unsigned)altitudeWarmup);
      }
    }else if(p0>0 && pFiltered>0){
      z=44330.0f*(1.0f-powf(pFiltered/p0,0.19029495f));
    }
  }
  seq++;
  uint32_t perfNow=millis();
  if(lastPerfAt==0){lastPerfAt=perfNow;lastPerfSamples=imuSamples;}
  if(perfNow-lastPerfAt>=10000UL){
    uint32_t elapsed=perfNow-lastPerfAt;
    Serial.printf("PERF,imu_hz=%.1f,gap_total=%lu,invalid_total=%lu,mqtt_pub=%lu\n",
      1000.0f*(imuSamples-lastPerfSamples)/elapsed,(unsigned long)gapSamples,(unsigned long)badSamples,(unsigned long)mqttPublishedCount);
    lastPerfAt=perfNow;lastPerfSamples=imuSamples;
  }
  if(seq%5==0){
    float hdg=wrap360(yaw/RAD+headingOffset);
    float rollDeg=roll/RAD;
    float pitchDeg=pitch/RAD;
    if (serialReadyForLog()) {
      Serial.printf("D,%lu,%lu,%.4f,%.4f,%.4f,%.5f,%.5f,%.5f,%.3f,%.2f,%.2f,%.2f,%.2f,%d,%.3f,%.3f,%.3f,%.3f,%.3f,%d\n",
        (unsigned long)seq,(unsigned long)now,ax,ay,az,gx,gy,gz,pressure,temp,rollDeg,pitchDeg,hdg,stationary,x,y,z,vx,vy,errorCode);
    }
    publishTelemetryMqtt(seq, perfNow, ax, ay, az, gx, gy, gz, rollDeg, pitchDeg, hdg);
  }
}

static void processSerialCommand(String cmd) {
  cmd.trim();
  if (cmd.isEmpty()) return;

  // Case-sensitive config commands (Wi-Fi password, broker URI, device ID)
  if (cmd.startsWith("SETWIFI:") || cmd.startsWith("setwifi:")) {
    String rest = cmd.substring(8);
    int comma = rest.indexOf(',');
    if (comma <= 0) {
      Serial.println("CFG,ERR_SETWIFI_USAGE,SETWIFI:<ssid>,<password>");
      return;
    }
    cfgWifiSsid = rest.substring(0, comma);
    cfgWifiPass = rest.substring(comma + 1);
    cfgWifiSsid.trim();
    saveConfigString("ssid", cfgWifiSsid);
    saveConfigString("pass", cfgWifiPass);
    Serial.printf("CFG,WIFI_SAVED,ssid=%s\n", cfgWifiSsid.c_str());
    WiFi.disconnect(true);
    startWifiConnect();
    return;
  }
  if (cmd.startsWith("SETBROKER:") || cmd.startsWith("setbroker:")) {
    String uri = cmd.substring(10);
    uri.trim();
    if (uri.isEmpty()) {
      Serial.println("CFG,ERR_SETBROKER_EMPTY");
      return;
    }
    cfgBrokerUri = uri;
    saveConfigString("broker", cfgBrokerUri);
    Serial.printf("CFG,BROKER_SAVED,uri=%s\n", cfgBrokerUri.c_str());
    stopMqttClient();
    if (WiFi.status() == WL_CONNECTED) startMqttClient();
    return;
  }
  if (cmd.startsWith("SETID:") || cmd.startsWith("setid:")) {
    String devId = cmd.substring(6);
    devId.trim();
    if (devId.isEmpty()) {
      Serial.println("CFG,ERR_SETID_EMPTY");
      return;
    }
    cfgDeviceId = devId;
    saveConfigString("devid", cfgDeviceId);
    Serial.printf("CFG,DEVID_SAVED,id=%s\n", cfgDeviceId.c_str());
    stopMqttClient();
    if (WiFi.status() == WL_CONNECTED) startMqttClient();
    return;
  }
  if (cmd.startsWith("SETMAC:") || cmd.startsWith("setmac:")) {
    String mac = cmd.substring(7);
    mac.trim();
    mac.toLowerCase();
    if (mac.length() != 17) {
      Serial.println("CFG,ERR_SETMAC_FORMAT,expected_aa:bb:cc:dd:ee:ff");
      return;
    }
    cfgBandMac = mac;
    saveConfigString("mac", cfgBandMac);
    Serial.printf("CFG,MAC_SAVED,mac=%s\n", cfgBandMac.c_str());
    if (client && client->isConnected()) {
      client->disconnect();
    }
    nextReconnectAt = 0;
    return;
  }
  if (cmd.startsWith("SETKEY:") || cmd.startsWith("setkey:")) {
    String keyHex = cmd.substring(7);
    if (parseAndSaveAuthKeyHex(keyHex)) {
      Serial.println("CFG,AUTH_KEY_SAVED");
    } else {
      Serial.println("CFG,ERR_AUTH_KEY_FORMAT,expected_32_hex_chars");
    }
    return;
  }

  String upper = cmd;
  upper.toUpperCase();

  if (upper == "PING" || upper == "START" || upper == "STOP" ||
      upper == "RESET" || upper == "ZERO" || upper.startsWith("HEADING:")) {
    handleCommand(upper);
  } else if (upper == "CFG") {
    printConfig();
  } else if (upper == "WIFICONNECT") {
    WiFi.disconnect(false);
    startWifiConnect();
  } else if (upper == "MQTTSTATUS") {
    Serial.printf("MQTT,STATUS,started=%d,connected=%d,pub=%lu,uri=%s,topic=%s\n",
                  mqttStarted ? 1 : 0, mqttConnected ? 1 : 0,
                  (unsigned long)mqttPublishedCount,
                  cfgBrokerUri.c_str(), mqttDataTopic.c_str());
  } else if (upper == "STATUS") {
    Serial.printf("STATUS,connected=%d,key_stored=%d,authenticated=%d,rx_packets=%lu,legacy_packets=%lu,frames=%lu,invalid=%lu,tx_ok=%d,rx_age_ms=%lu,mtu_mode=%u,send_ms=%lu,peer_keys=%lu,aes_sent=%lu,wifi=%d,mqtt=%d\n",
                  client && client->isConnected(), getKey() ? 1 : 0, authenticated ? 1 : 0,
                  (unsigned long)rawRxCount, (unsigned long)legacyRxCount, (unsigned long)frameCount,
                  (unsigned long)invalidFrames, txCompleted ? 1 : 0,
                  rxLastAt ? (unsigned long)(millis() - rxLastAt) : 0UL,
                  mtu23Mode ? 23U : 247U, (unsigned long)sendDurationMs,
                  (unsigned long)peerKeyCount, (unsigned long)aesResponseCount,
                  WiFi.status() == WL_CONNECTED ? 1 : 0, mqttConnected ? 1 : 0);
  } else if (upper == "AUTOON") {
    autoEnabled = true; manualDisconnect = false; nextReconnectAt = 0; Serial.println("AUTO,ENABLED");
  } else if (upper == "AUTOOFF") {
    autoEnabled = false; Serial.println("AUTO,DISABLED");
  } else if (upper == "SPO2WATCH") {
    startSpo2Watch();
  } else if (upper == "SPO2STOP") {
    spo2WatchActive = false; Serial.printf("SPO2,WATCH_STOPPED,raw_events=%lu\n", (unsigned long)spo2Events);
  } else if (upper == "HRSTATUS") {
    Serial.printf("HR,STATUS,authenticated=%d,subscribed=%d,streaming=%d,packets=%lu,last_bpm=%d,age_ms=%lu,restarts=%lu,retries_since_packet=%u\n",
                  authenticated, hrSubscribed, hrStreaming, (unsigned long)hrPackets, lastBpm,
                  lastHrAt ? (unsigned long)(millis() - lastHrAt) : 0UL,
                  (unsigned long)hrRestartCount, (unsigned)hrRestartsInSession);
  } else if (upper == "BAT") {
    readBattery();
  } else if (upper == "HRON") {
    commandHeartRate(true, true);
  } else if (upper == "HROFF") {
    commandHeartRate(true, false);
  } else if (upper == "HRM") {
    commandHeartRate(false, true);
  } else if (upper == "HRRETRY") {
    setupHeartRate();
  } else if (upper == "SPO2CAP") {
    Serial.println("SPO2,CAPABILITY,REMOTE_START=UNVERIFIED,RESULT_DECODE=UNVERIFIED,NO_SPO2_COMMAND_SENT");
  } else if (upper == "MTU23" || upper == "MTU247") {
    if (client && client->isConnected()) Serial.println("BLE,DISCONNECT_FIRST_TO_CHANGE_MTU");
    else {
      mtu23Mode = (upper == "MTU23");
      NimBLEDevice::setMTU(mtu23Mode ? 23 : 247);
      autoScanDone = false;
      Serial.printf("BLE,MTU_MODE_SET=%u\n", mtu23Mode ? 23U : 247U);
    }
  } else if (upper == "SEND" && client && client->isConnected()) {
    if (txLastMs && millis() - txLastMs < 30000) Serial.println("AUTH,COOLDOWN_30S");
    else {
      connectedAt = millis(); gotStart = false; rxFrameReady = false; expected = received = 0;
      started = beginAuth();
    }
  } else if (upper == "SCAN" && (!client || !client->isConnected())) {
    manualDisconnect = false; nextReconnectAt = 0; connectBand();
  } else if (upper == "DISCONNECT" && client && client->isConnected()) {
    manualDisconnect = true; client->disconnect(); Serial.println("BLE,MANUAL_DISCONNECT_AUTO_PAUSED");
  } else {
    Serial.println("CMD,UNKNOWN");
  }
}

void setup(){
  Serial.begin(115200);
  delay(700);
  loadConfig();
  sensorSetup();
  Serial.printf("STATUS,%s\n", FW_VERSION);
  bool cryptoOK = B163::inverseSelfTest();
  bool aesOK = AES128::selfTest();
  Serial.printf("CRYPTO,INVERSE_SELFTEST=%s,AES_SELFTEST=%s\n",
                cryptoOK ? "PASS" : "FAIL", aesOK ? "PASS" : "FAIL");
  if(!cryptoOK || !aesOK){Serial.println("CRYPTO,HALT_UNSAFE_ECC");while(true)delay(1000);}
  NimBLEDevice::init("C6-ZUPT-MiBand6");
  NimBLEDevice::setMTU(23);
  telemetryQueue = xQueueCreate(1, sizeof(TelemetrySnapshot));
  if (telemetryQueue) {
    xTaskCreate(mqttPublishTask, "mqtt_pub", 4096, nullptr, 1, &mqttPubTaskHandle);
  }
  nextReconnectAt = millis() + 8000UL;
  startWifiConnect();
  printConfig();
  Serial.println("HELP,CFG SETWIFI:ssid,pass SETBROKER:uri SETID:id SETMAC:mac SETKEY:hex WIFICONNECT MQTTSTATUS START STOP RESET ZERO PING HEADING:NN STATUS BAT SEND HRON HROFF HRM HRRETRY HRSTATUS AUTOON AUTOOFF SCAN DISCONNECT");
}

void loop(){
  while(Serial.available()){
    char ch = (char)Serial.read();
    if(ch == '\r' || ch == '\n'){
      processSerialCommand(commandLine);
      commandLine = "";
    } else if(commandLine.length() < 160) {
      commandLine += ch;
    }
  }

  networkLoop();

  if(client && client->isConnected()){
    if(rxFrameReady){rxFrameReady=false;handlePayload(pending,received,endpoint);resetRxAssembly();}
    if(gotChallenge)processPeerChallenge();
    if(hrSetupPending)setupHeartRate();
    if(autoEnabled && authenticated && autoHrEnabled && hrSubscribed && hrStreaming){
      uint32_t now=millis();
      if (hrControl && (now - lastHrPingAt >= HR_PING_INTERVAL_MS)) {
        lastHrPingAt = now;
        uint8_t ping = 0x16;
        bool needResp = !hrControl->canWriteNoResponse();
        hrControl->writeValue(&ping, 1, needResp);
        if (lastHrAt == 0 || (now - lastHrAt >= 20000UL)) {
          uint8_t trigger[] = {0x15, 0x02, 0x01};
          delay(20);
          hrControl->writeValue(trigger, sizeof(trigger), true);
        }
      }
      uint32_t base=lastHrAt?lastHrAt:hrStartAt;
      if(base && now-base>HR_STALE_MS){
        if(!hrStaleSince){hrStaleSince=now;Serial.printf("HR,STALE,age_ms=%lu,connected=1\n",(unsigned long)(now-base));Serial.printf("VITAL,HR,-1,%lu,STALE\n",(unsigned long)now);hrValidReported=false;}
        if(hrRestartsInSession<MAX_HR_RESTARTS && (!lastHrRetryAt || now-lastHrRetryAt>=HR_RESTART_COOLDOWN_MS)){
          lastHrRetryAt=now;hrRestartsInSession++;hrRestartCount++;
          Serial.printf("AUTO,HR_STALE_RESTART,attempt=%u,total=%lu\n",(unsigned)hrRestartsInSession,(unsigned long)hrRestartCount);
          commandHeartRate(true,false);delay(80);commandHeartRate(true,true);
        }else if(hrRestartsInSession>=MAX_HR_RESTARTS && (!lastStaleWarn || now-lastStaleWarn>120000UL)){
          lastStaleWarn=now;Serial.println("HR,NO_DATA_RETRY_LIMIT_REACHED,NO_VITALS_INFERRED");
        }
      }
    }
    if(autoEnabled && !authenticated && !started && haveAuthKey && authRxSubscribed && millis()-connectedAt>1000 && millis()-authAttemptAt>1500){
      authAttemptAt=millis();Serial.println("AUTO,AUTH_START");started=beginAuth();
    }
    if(spo2Probe && millis()-spo2StartedAt>60000){spo2Probe=false;Serial.println("SPO2,PROBE_END_NO_STANDARD_GATT_SPO2_REPORT_OBSERVED");}
    if(millis()-lastBat>60000){lastBat=millis();readBattery();}
    if(started&&!authenticated&&millis()-connectedAt>45000){
      Serial.printf("AUTH,TIMEOUT,rx_packets=%lu,frames=%lu\n",(unsigned long)rawRxCount,(unsigned long)frameCount);
      started=false;
      if(autoEnabled){Serial.println("AUTO,AUTH_TIMEOUT_RECONNECT");client->disconnect();}
    }
  }else{
    if(wasConnected){
      Serial.println("BLE,DISCONNECTED");
      Serial.printf("VITAL,BLE,DISCONNECTED,%lu,NO_DATA\n",(unsigned long)millis());
      Serial.printf("VITAL,HR,-1,%lu,UNAVAILABLE\n",(unsigned long)millis());
      hrValidReported=false;
      if(!manualDisconnect)scheduleRetry();
      spo2WatchActive=false;spo2TraceA=spo2TraceB=nullptr;spo2TraceASub=spo2TraceBSub=false;
      tx=rx=bat=legacyAuth=hrMeasurement=hrControl=nullptr;
      hrSubscribed=false;hrStreaming=false;hrSetupPending=false;spo2Probe=false;
      hrStartAt=lastHrAt=lastHrPingAt=0;hrUpdatedEpochMs=0;hrRestartsInSession=0;lastHrRetryAt=0;hrStaleSince=0;
      lastBatteryValue=-1;authRxSubscribed=legacyRxSubscribed=false;
      authenticated=false;started=false;gotChallenge=false;
      resetRxAssembly();rxFrameReady=false;forgetSecrets();
    }
    wasConnected=false;
    bool mqttHandshaking = (WiFi.status() == WL_CONNECTED && mqttStarted && !mqttConnected);
    if(autoEnabled && !manualDisconnect && !mqttHandshaking && millis()>=nextReconnectAt){
      nextReconnectAt=millis()+30000;lastScan=millis();connectBand();
    }
  }

  sensorLoop();
  if (!imuOK) {
    static uint8_t i2cBootRetries = 0;
    static uint32_t lastI2cRetryMs = 0;
    uint32_t nowMs = millis();
    if (i2cBootRetries < 5 && (nowMs - lastI2cRetryMs >= 5000UL)) {
      i2cBootRetries++;
      lastI2cRetryMs = nowMs;
      Serial.printf("I2C,AUTO_RETRY,attempt=%u\n", (unsigned)i2cBootRetries);
      sensorSetup();
    }
  }
  if (!running && mqttConnected) {
    static uint32_t lastFallbackPubMs = 0;
    uint32_t nowMs = millis();
    if (nowMs - lastFallbackPubMs >= 1000UL) {
      lastFallbackPubMs = nowMs;
      errorCode = 1;
      publishTelemetryMqtt(seq++, nowMs, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
    }
  }
  delay(1);
}
