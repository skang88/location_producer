// Mi Band 6 / ESP32-C6 STEP6-G: MTU 23 controlled A/B diagnostic.
// NimBLE-Arduino 2.x; ESP32 Arduino core 3.3.x.
// Based on public Huami 2021 framing. Not yet verified on Mi Band 6 hardware.
// Reuses STEP6-A NVS key; never prints key or raw shared secret.
#include <Arduino.h>
#include <Wire.h>
#include <Adafruit_LSM6DS33.h>
#include <Adafruit_BMP3XX.h>
#include <math.h>
#include <NimBLEDevice.h>
#include <Preferences.h>
#include <esp_random.h>
#include <mbedtls/aes.h>
#include <string.h>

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
// Fast binary-polynomial extended Euclid inverse in GF(2^163),
// modulus x^163+x^7+x^6+x^3+1. 12 limbs leave ample space for
// unreduced Bezout polynomials. This replaces costly exponentiation.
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
 // irreducible polynomial x^163 + x^7 + x^6 + x^3 + 1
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
 // Reduce the resulting polynomial modulo the field polynomial.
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

static const char *MAC="f8:a4:f8:b4:1d:e5";
static const NimBLEUUID SVC((uint16_t)0xfee0);
static const NimBLEUUID AUTH_TX_UUID("00000016-0000-3512-2118-0009af100700");
static const NimBLEUUID AUTH_RX_UUID("00000017-0000-3512-2118-0009af100700");
static const NimBLEUUID LEGACY_AUTH_UUID("00000009-0000-3512-2118-0009af100700");
static NimBLEClient* client=nullptr;
static NimBLERemoteCharacteristic *tx=nullptr,*rx=nullptr,*bat=nullptr,*legacyAuth=nullptr;
static NimBLERemoteCharacteristic *hrMeasurement=nullptr,*hrControl=nullptr;
static bool hrSubscribed=false,hrStreaming=false,spo2Probe=false;
static uint32_t hrPackets=0,lastHrAt=0,spo2StartedAt=0;
static bool hrValidReported=false;
static uint32_t hrStartAt=0,hrRestartCount=0,hrStaleSince=0,lastStaleWarn=0;
static int lastBatteryValue=-1;
static const uint32_t HR_STALE_MS=45000UL, HR_RESTART_COOLDOWN_MS=60000UL;
static const uint8_t MAX_HR_RESTARTS=3;
static uint8_t hrRestartsInSession=0;
static int lastBpm=-1;
static bool hrSetupPending=false;
// Step 8: fixed band, auto-recovery, and opt-in passive SpO2 diagnostic.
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
static bool cryptoPending=false; static uint8_t cryptoPacket[67]; static uint8_t cryptoLen=0;
static uint32_t peerKeyCount=0, aesResponseCount=0;
static bool rxFrameReady=false; static uint8_t nextChunk=0; static uint8_t lastRxHandle=0;
static uint32_t completedFrames=0;
static uint8_t bandChallenge[16],bandPub[48];
static String commandLine;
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
static bool aesBlock(const uint8_t key[16],const uint8_t input[16],uint8_t out[16]){
 mbedtls_aes_context c;mbedtls_aes_init(&c);
 int ret=mbedtls_aes_setkey_enc(&c,key,128);
 if(ret==0)ret=mbedtls_aes_crypt_ecb(&c,MBEDTLS_AES_ENCRYPT,input,out);
 mbedtls_aes_free(&c);return ret==0;
}
// Huami 2021 chunk format, based on Gadgetbridge Huami2021ChunkedEncoder.
// First frame: [03 flags 00 handle chunk=0] [length U32LE] [endpoint U16LE] [payload].
// Subsequent:  [03 flags 00 handle chunk-index] [payload].
// Extended flags are used for auth; unencrypted, initially MTU 23.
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
 // Huami2021 auth init: subcommand 0x04 + 48-byte ECDH public key.
 uint8_t msg[52]={0x04,0x02,0x00,0x02};memcpy(msg+4,publicKey,48);
 Serial.println("AUTH,SENDING_GADGETBRIDGE_FORMAT_PUBLIC_KEY");
 rawRxCount=0;legacyRxCount=0;frameCount=0;invalidFrames=0;rxLastAt=legacyRxLastAt=0;authenticated=false;gotChallenge=false;peerKeyCount=0;aesResponseCount=0;
 uint32_t sendAt=millis();
 bool ok=sendEndpoint(0x0082,msg,sizeof(msg));sendDurationMs=millis()-sendAt;txCompleted=ok;txLastMs=millis();
 Serial.printf("AUTH,TX_ELAPSED_MS=%lu\n",(unsigned long)sendDurationMs);
 Serial.println(ok?"AUTH,PUBLIC_KEY_WRITE_OK_NOT_ACCEPTANCE":"AUTH,PUBLIC_KEY_SEND_FAILED");
 return ok;
}
// A fully reassembled 2021 authentication frame is parsed ONLY on the main loop.
// NimBLE callback must not perform expensive ECDH computation or blocking BLE writes.
static void handlePayload(const uint8_t* payload,size_t len,uint16_t ep){
 frameCount++;
 Serial.printf("AUTH,FRAME_COMPLETE,count=%lu,endpoint=0x%04X,len=%u,opcode=0x%02X\n",
    (unsigned long)frameCount,ep,(unsigned)len,len?payload[0]:0);
 if(ep!=0x0082 || len<3){Serial.println("AUTH,UNEXPECTED_FRAME");return;}
 if(payload[0]==0x10 && payload[1]==0x04 && payload[2]==0x01){
   // Gadgetbridge InitOperation2021: 3-byte status + 16 random + 48 remote key.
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
// Called only from loop, after RX frame processing, to keep BLE callback responsive.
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
 // Gadgetbridge: AES_session[i] = ECDH_shared[i+8] XOR 16-byte original auth token[i].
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
// Heart Rate Measurement 0x2A37: flags byte + 8/16-bit BPM, optional fields.
static void hrNotify(NimBLERemoteCharacteristic*,uint8_t* data,size_t n,bool){
 if(n<2){Serial.println("HR,INVALID_PACKET");return;}
 int bpm=(data[0]&1)?(n>=3?(int)data[1]|((int)data[2]<<8):-1):(int)data[1];
 if(bpm<1 || bpm>240){Serial.printf("HR,INVALID_BPM=%d\n",bpm);return;}
 lastBpm=bpm;lastHrAt=millis();hrValidReported=true;hrPackets++;hrRestartsInSession=0;hrStaleSince=0;
 Serial.printf("HR,bpm=%d,packets=%lu,source=0x2A37\n",bpm,(unsigned long)hrPackets);
 Serial.printf("VITAL,HR,%d,%lu,VALID\n",bpm,(unsigned long)lastHrAt);
}
static void commandHeartRate(bool continuous,bool enabled);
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
 uint8_t b[]={0x15,(uint8_t)(continuous?0x02:0x01),(uint8_t)(enabled?1:0)};
 bool ok=hrControl->writeValue(b,sizeof(b),true);
 if(ok && continuous){hrStreaming=enabled;if(enabled){hrStartAt=millis();}else{hrStartAt=0;}}
 Serial.printf("HR,CONTROL,mode=%s,enabled=%d,write=%d\n",continuous?"continuous":"manual",enabled?1:0,ok?1:0);
}
static void spo2TraceNotify(NimBLERemoteCharacteristic* ch,uint8_t* data,size_t n,bool){
 if(!spo2WatchActive)return;
 spo2Events++;lastSpo2EventAt=millis();
 // Diagnostic data only: this is NOT a confirmed SpO2 result or measurement command.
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
 Serial.println("BLE,SCAN_START");autoScanDone=true;
 NimBLEScan* scan=NimBLEDevice::getScan();scan->setActiveScan(true);
 NimBLEScanResults results=scan->getResults(5000,false);
 NimBLEAddress address;bool found=false;
 for(int i=0;i<results.getCount();i++){
  auto* device=results.getDevice(i);if(!device)continue;
  String mac(device->getAddress().toString().c_str());mac.toLowerCase();
  if(mac==MAC){address=device->getAddress();found=true;Serial.printf("BLE,BAND_FOUND,rssi=%d\n",device->getRSSI());break;}
 }
 scan->clearResults();if(!found){Serial.println("BLE,NOT_FOUND");scheduleRetry();return;}
 if(!client)client=NimBLEDevice::createClient();
 // NimBLE preferred ATT MTU is set before connection. Reconnect required after mode change.
 NimBLEDevice::setMTU(mtu23Mode?23:247);
 Serial.printf("BLE,MTU_REQUEST=%u\n",mtu23Mode?23U:247U);
 Serial.println("BLE,CONNECTING");
 if(!client->connect(address)){Serial.println("BLE,CONNECT_FAILED");scheduleRetry();return;}
 Serial.printf("BLE,CONNECTED,mtu=%u\n",(unsigned)client->getMTU());Serial.printf("VITAL,BLE,CONNECTED,%lu,AUTH_PENDING\n",(unsigned long)millis());wasConnected=true;reconnectFailures=0;nextReconnectAt=0;authAttemptAt=0;authenticated=false;hrSubscribed=false;hrStreaming=false;hrSetupPending=false;hrStartAt=lastHrAt=0;hrRestartsInSession=0;lastHrRetryAt=0;hrStaleSince=0;lastBatteryValue=-1;hrMeasurement=hrControl=nullptr;gotStart=false;rxFrameReady=false;expected=received=0;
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
Adafruit_LSM6DS33 imu;
Adafruit_BMP3XX bmp;
bool imuOK=false,bmpOK=false,running=false,calibrating=false;
const float G=9.80665f, RAD=0.01745329252f;
const uint32_t PERIOD_US=10000; // 100 Hz
uint32_t nextUs=0,seq=0,lastSend=0;
float gyroBias[3]={0},accNorm0=G;
float roll=0,pitch=0,yaw=0,headingOffset=0;
float vx=0,vy=0,x=0,y=0,z=0;
float p0=0,pFiltered=0,temp=0,pressure=0;
float accSmooth=G,gyroSmooth=0,activity=0;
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
String command;

void status(const char *s){Serial.print("STATUS,");Serial.println(s);}
float wrap360(float v){while(v<0)v+=360;while(v>=360)v-=360;return v;}
void resetMotion(){x=y=z=vx=vy=0;seq=0;stationary=1;stationaryCount=movingCount=0;lastUpdateUs=0;repeatedMoving=0;errorCode=0;}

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
void sensorSetup(){
  Serial.begin(115200);delay(900);
  Wire.begin();Wire.setClock(100000);
  status("FW_V1_2_USB_ONLY");
  for(int attempt=0;attempt<3 && !imuOK;attempt++){
    imuOK=imu.begin_I2C(0x6A);
    if(!imuOK)delay(200);
  }
  for(int attempt=0;attempt<3 && !bmpOK;attempt++){
    bmpOK=bmp.begin_I2C(0x77);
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
void sensorLoop(){
  if(!running)return;
  uint32_t now=micros();
  if((int32_t)(now-nextUs)<0)return;
  nextUs+=PERIOD_US;
  if((int32_t)(now-nextUs)>PERIOD_US*3)nextUs=now+PERIOD_US;
  float dt=lastUpdateUs?((uint32_t)(now-lastUpdateUs))*1e-6f:0.01f;
  lastUpdateUs=now;
  // A stalled I2C read must not become a large integration step.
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
  // Identical six-axis frames during movement can indicate a stale I2C frame.
  bool identical=(ax==lastAx&&ay==lastAy&&az==lastAz&&gx==lastGx&&gy==lastGy&&gz==lastGz);
  lastAx=ax;lastAy=ay;lastAz=az;lastGx=gx;lastGy=gy;lastGz=gz;
  if(!stationary&&identical){if(repeatedMoving<255)repeatedMoving++;}else repeatedMoving=0;
  bool stale=(repeatedMoving>=3);
  if(stale||gap){
    if(gap)gapSamples++;
    errorCode=stale?3:4;
    // No position integration across an invalid/stalled interval.
    vx=vy=0;stationary=1;stationaryCount=movingCount=0;
    if(stale&&badSamples++%20==0)status("IMU_STALE_FRAME");
    if(gap&&badSamples++%20==0)status("SAMPLE_GAP");
    return;
  }
  errorCode=0;imuSamples++;
  // Complementary tilt: accelerometer corrects roll/pitch mainly while foot is stationary.
  float rollA=atan2f(ay,az),pitchA=atan2f(-ax,sqrtf(ay*ay+az*az));
  roll+=gx*dt;pitch+=gy*dt;
  float tiltAlpha=stationary?0.035f:0.001f;
  // Correct shortest angular distance across +/-PI instead of averaging across wrap.
  roll+=tiltAlpha*atan2f(sinf(rollA-roll),cosf(rollA-roll));
  pitch+=tiltAlpha*atan2f(sinf(pitchA-pitch),cosf(pitchA-pitch));
  roll=atan2f(sinf(roll),cosf(roll));
  pitch=atan2f(sinf(pitch),cosf(pitch));
  yaw+=gz*dt;
  float cr=cosf(roll),sr=sinf(roll),cp=cosf(pitch),sp=sinf(pitch),cy=cosf(yaw),sy=sinf(yaw);
  // Rotate body acceleration into navigation frame (approximate ZYX orientation).
  float nx=(cy*cp)*ax+(cy*sp*sr-sy*cr)*ay+(cy*sp*cr+sy*sr)*az;
  float ny=(sy*cp)*ax+(sy*sp*sr+cy*cr)*ay+(sy*sp*cr-cy*sr)*az;
  // Stationary detector with hysteresis and dwell: thresholds need field tuning.
  accSmooth=0.85f*accSmooth+0.15f*fabsf(an-accNorm0);
  gyroSmooth=0.85f*gyroSmooth+0.15f*gn;
  bool quiet=(accSmooth<0.30f && gyroSmooth<0.12f);
  if(quiet){stationaryCount++;movingCount=0;}else{movingCount++;stationaryCount=0;}
  if(stationaryCount>=12)stationary=1;
  if(movingCount>=4)stationary=0;
  if(stationary){vx=vy=0; // ZUPT
    // Slowly refine gyro bias only in confirmed static periods.
    for(int i=0;i<3;i++){
      float raw=i==0?g.gyro.x:(i==1?g.gyro.y:g.gyro.z);
      gyroBias[i]=0.9995f*gyroBias[i]+0.0005f*raw;
    }
  }else{
    float lx=nx,ly=ny; // horizontal gravity is zero in level navigation frame
    // Conservative deadband limits noise, but not drift between foot contacts.
    if(fabsf(lx)<0.12f)lx=0;
    if(fabsf(ly)<0.12f)ly=0;
    vx+=lx*dt;vy+=ly*dt;
    float speed=hypotf(vx,vy);
    if(speed>3.5f){vx*=3.5f/speed;vy*=3.5f/speed;}
    x+=vx*dt;y+=vy*dt;
  }
  if(bmpOK && (seq%10==0) && bmp.performReading()){
    pressure=bmp.pressure/100.0f;temp=bmp.temperature;
    if(pFiltered<=0)pFiltered=pressure;
    pFiltered=0.97f*pFiltered+0.03f*pressure;
    // Discard BMP startup settling readings. Do not treat early calibration pressure as a floor change.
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
  // Diagnose actual sample throughput; do not claim 100 Hz if BLE/I2C work stalls the loop.
  uint32_t perfNow=millis();
  if(lastPerfAt==0){lastPerfAt=perfNow;lastPerfSamples=imuSamples;}
  if(perfNow-lastPerfAt>=10000UL){
    uint32_t elapsed=perfNow-lastPerfAt;
    Serial.printf("PERF,imu_hz=%.1f,gap_total=%lu,invalid_total=%lu\n",
      1000.0f*(imuSamples-lastPerfSamples)/elapsed,(unsigned long)gapSamples,(unsigned long)badSamples);
    lastPerfAt=perfNow;lastPerfSamples=imuSamples;
  }
  // USB bandwidth: 20Hz packets; timestamp micros rolls over naturally.
  if(seq%5==0){
    float hdg=wrap360(yaw/RAD+headingOffset);
    Serial.printf("D,%lu,%lu,%.4f,%.4f,%.4f,%.5f,%.5f,%.5f,%.3f,%.2f,%.2f,%.2f,%.2f,%d,%.3f,%.3f,%.3f,%.3f,%.3f,%d\n",
      (unsigned long)seq,(unsigned long)now,ax,ay,az,gx,gy,gz,pressure,temp,roll/RAD,pitch/RAD,hdg,stationary,x,y,z,vx,vy,errorCode);
  }
}


void setup(){Serial.begin(115200);delay(700);
 sensorSetup();
 Serial.println("STATUS,C6_STEP9_V2_ZUPT_MIBAND6_VITAL");
 Serial.println("NOTE,EXPERIMENTAL_REAL_ECDH_AES_BAND_ACK_REQUIRED");
 bool cryptoOK=B163::inverseSelfTest();
 Serial.printf("CRYPTO,INVERSE_SELFTEST=%s\n",cryptoOK?"PASS":"FAIL");
 if(!cryptoOK){Serial.println("CRYPTO,HALT_UNSAFE_ECC");while(true)delay(1000);}
 NimBLEDevice::init("C6-ZUPT-MiBand6");
 NimBLEDevice::setMTU(23);
 Serial.println("HELP,START STOP RESET ZERO PING HEADING:NN STATUS BAT SEND HRON HROFF HRM HRRETRY HRSTATUS SPO2CAP SPO2WATCH SPO2STOP AUTOON AUTOOFF SCAN DISCONNECT");
}
void loop(){
 while(Serial.available()){
  char ch=(char)Serial.read();
  if(ch=='\r'||ch=='\n'){
   commandLine.trim();
   if(commandLine=="PING" || commandLine=="START" || commandLine=="STOP" || commandLine=="RESET" || commandLine=="ZERO" || commandLine.startsWith("HEADING:"))handleCommand(commandLine);
   else if(commandLine=="STATUS")Serial.printf("STATUS,connected=%d,key_stored=%d,authenticated=%d,rx_packets=%lu,legacy_packets=%lu,frames=%lu,invalid=%lu,tx_ok=%d,rx_age_ms=%lu,mtu_mode=%u,send_ms=%lu,peer_keys=%lu,aes_sent=%lu\n",client&&client->isConnected(),getKey()?1:0,authenticated?1:0,(unsigned long)rawRxCount,(unsigned long)legacyRxCount,(unsigned long)frameCount,(unsigned long)invalidFrames,txCompleted?1:0,rxLastAt?(unsigned long)(millis()-rxLastAt):0UL,mtu23Mode?23U:247U,(unsigned long)sendDurationMs,(unsigned long)peerKeyCount,(unsigned long)aesResponseCount);
   else if(commandLine=="AUTOON"){autoEnabled=true;manualDisconnect=false;nextReconnectAt=0;Serial.println("AUTO,ENABLED");}
   else if(commandLine=="AUTOOFF"){autoEnabled=false;Serial.println("AUTO,DISABLED");}
   else if(commandLine=="SPO2WATCH")startSpo2Watch();
   else if(commandLine=="SPO2STOP"){spo2WatchActive=false;Serial.printf("SPO2,WATCH_STOPPED,raw_events=%lu\n",(unsigned long)spo2Events);}
   else if(commandLine=="HRSTATUS")Serial.printf("HR,STATUS,authenticated=%d,subscribed=%d,streaming=%d,packets=%lu,last_bpm=%d,age_ms=%lu,restarts=%lu,retries_since_packet=%u\n",authenticated,hrSubscribed,hrStreaming,(unsigned long)hrPackets,lastBpm,lastHrAt?(unsigned long)(millis()-lastHrAt):0UL,(unsigned long)hrRestartCount,(unsigned)hrRestartsInSession);
   else if(commandLine=="BAT")readBattery();
   else if(commandLine=="HRON")commandHeartRate(true,true);
   else if(commandLine=="HROFF")commandHeartRate(true,false);
   else if(commandLine=="HRM")commandHeartRate(false,true);
   else if(commandLine=="HRRETRY")setupHeartRate();
   else if(commandLine=="SPO2CAP")Serial.println("SPO2,CAPABILITY,REMOTE_START=UNVERIFIED,RESULT_DECODE=UNVERIFIED,NO_SPO2_COMMAND_SENT");
   else if(commandLine=="MTU23" || commandLine=="MTU247"){
     if(client && client->isConnected())Serial.println("BLE,DISCONNECT_FIRST_TO_CHANGE_MTU");
     else {mtu23Mode=(commandLine=="MTU23"); NimBLEDevice::setMTU(mtu23Mode?23:247);autoScanDone=false;Serial.printf("BLE,MTU_MODE_SET=%u\n",mtu23Mode?23U:247U);}
   }
   else if(commandLine=="SEND" && client && client->isConnected()){
     if(txLastMs && millis()-txLastMs<30000){Serial.println("AUTH,COOLDOWN_30S");}
     else {connectedAt=millis();gotStart=false;rxFrameReady=false;expected=received=0;started=beginAuth();}
   }
   else if(commandLine=="SCAN" && (!client || !client->isConnected())){manualDisconnect=false;nextReconnectAt=0;connectBand();}
   else if(commandLine=="DISCONNECT" && client && client->isConnected()){manualDisconnect=true;client->disconnect();Serial.println("BLE,MANUAL_DISCONNECT_AUTO_PAUSED");}
   else if(commandLine.length())Serial.println("CMD,UNKNOWN");
   commandLine="";
  }else if(commandLine.length()<64)commandLine+=ch;
 }
 if(client && client->isConnected()){
  if(rxFrameReady){rxFrameReady=false;handlePayload(pending,received,endpoint);resetRxAssembly();}
  if(gotChallenge)processPeerChallenge();
  if(hrSetupPending)setupHeartRate();
  if(autoEnabled && authenticated && autoHrEnabled && hrSubscribed && hrStreaming){
   uint32_t now=millis();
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
  if(millis()-lastBat>10000){lastBat=millis();readBattery();}
  if(started&&!authenticated&&millis()-connectedAt>45000){Serial.printf("AUTH,TIMEOUT,rx_packets=%lu,frames=%lu\n",(unsigned long)rawRxCount,(unsigned long)frameCount);started=false;
    if(autoEnabled){Serial.println("AUTO,AUTH_TIMEOUT_RECONNECT");client->disconnect();}
  }
 }else{
  if(wasConnected){Serial.println("BLE,DISCONNECTED");Serial.printf("VITAL,BLE,DISCONNECTED,%lu,NO_DATA\n",(unsigned long)millis());Serial.printf("VITAL,HR,-1,%lu,UNAVAILABLE\n",(unsigned long)millis());hrValidReported=false;if(!manualDisconnect)scheduleRetry();spo2WatchActive=false;spo2TraceA=spo2TraceB=nullptr;spo2TraceASub=spo2TraceBSub=false;tx=rx=bat=legacyAuth=hrMeasurement=hrControl=nullptr;hrSubscribed=false;hrStreaming=false;hrSetupPending=false;spo2Probe=false;hrStartAt=lastHrAt=0;hrRestartsInSession=0;lastHrRetryAt=0;hrStaleSince=0;lastBatteryValue=-1;authRxSubscribed=legacyRxSubscribed=false;authenticated=false;started=false;gotChallenge=false;resetRxAssembly();rxFrameReady=false;forgetSecrets();}
  wasConnected=false;
  if(autoEnabled && !manualDisconnect && millis()>=nextReconnectAt){nextReconnectAt=millis()+30000;lastScan=millis();connectBand();}
 }
 sensorLoop();
 delay(1);
}
