// C6_ZUPT_BASE_v1_1 - XIAO ESP32-C6 / LSM6DS3 (0x6A) / BMP388 (0x77)
// Libraries: Adafruit LSM6DS, Adafruit BMP3XX, Adafruit Unified Sensor, Adafruit BusIO
// USB protocol compatible with ZUPT_S26_S61_v9_10 (21 comma-separated fields)
#include <Arduino.h>
#include <Wire.h>
#include <Adafruit_LSM6DS33.h>
#include <Adafruit_BMP3XX.h>
#include <math.h>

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
String command;

void status(const char *s){Serial.print("STATUS,");Serial.println(s);}
float wrap360(float v){while(v<0)v+=360;while(v>=360)v-=360;return v;}
void resetMotion(){x=y=z=vx=vy=0;seq=0;stationary=1;stationaryCount=movingCount=0;lastUpdateUs=0;}

void calibrate(){
  running=false; calibrating=true; status("CAL_START");
  float gs[3]={0},as=0,rs=0,ps=0,pp=0;int n=0,np=0;
  uint32_t start=millis();
  while(millis()-start<3000){
    sensors_event_t a,g,t;
    if(imuOK){
      imu.getEvent(&a,&g,&t);
      gs[0]+=g.gyro.x;gs[1]+=g.gyro.y;gs[2]+=g.gyro.z;
      float ax=a.acceleration.x,ay=a.acceleration.y,az=a.acceleration.z;
      as+=sqrtf(ax*ax+ay*ay+az*az);
      rs+=atan2f(ay,az);
      ps+=atan2f(-ax,sqrtf(ay*ay+az*az));n++;
    }
    if(bmpOK && bmp.performReading()){pp+=bmp.pressure/100.0f;np++;}
    delay(10);
  }
  if(n){for(int i=0;i<3;i++)gyroBias[i]=gs[i]/n;accNorm0=as/n;roll=rs/n;pitch=ps/n;}
  if(np){p0=pp/np;pFiltered=p0;}
  resetMotion();yaw=0;calibrating=false;running=imuOK;
  status("CAL_DONE");
}
void handleCommand(String s){
  s.trim();s.toUpperCase();
  if(s=="PING"){status("PONG");return;}
  if(s.startsWith("HEADING:")){headingOffset=wrap360(s.substring(8).toFloat());return;}
  if(s=="STOP"){running=false;status("STOPPED");return;}
  if(s=="RESET"||s=="START"){calibrate();return;}
  if(s=="ZERO"){resetMotion();status("ZEROED");return;}
}
void readSerial(){while(Serial.available()){char c=Serial.read();if(c=='\n'||c=='\r'){if(command.length())handleCommand(command);command="";}else if(command.length()<80)command+=c;}}

void setup(){
  Serial.begin(115200);delay(900);
  Wire.begin();Wire.setClock(100000);
  status("FW_V1_1_USB_ONLY");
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
void loop(){
  readSerial();
  if(!running)return;
  uint32_t now=micros();
  if((int32_t)(now-nextUs)<0)return;
  nextUs+=PERIOD_US;
  if((int32_t)(now-nextUs)>PERIOD_US*3)nextUs=now+PERIOD_US;
  float dt=lastUpdateUs?((uint32_t)(now-lastUpdateUs))*1e-6f:0.01f;
  lastUpdateUs=now;
  if(dt<0.002f||dt>0.08f)dt=0.01f;
  sensors_event_t a,g,t;imu.getEvent(&a,&g,&t);
  float ax=a.acceleration.x,ay=a.acceleration.y,az=a.acceleration.z;
  float gx=g.gyro.x-gyroBias[0],gy=g.gyro.y-gyroBias[1],gz=g.gyro.z-gyroBias[2];
  float an=sqrtf(ax*ax+ay*ay+az*az),gn=sqrtf(gx*gx+gy*gy+gz*gz);
  // Complementary tilt: accelerometer corrects roll/pitch mainly while foot is stationary.
  float rollA=atan2f(ay,az),pitchA=atan2f(-ax,sqrtf(ay*ay+az*az));
  roll+=gx*dt;pitch+=gy*dt;
  float tiltAlpha=stationary?0.035f:0.001f;
  roll=(1-tiltAlpha)*roll+tiltAlpha*rollA;
  pitch=(1-tiltAlpha)*pitch+tiltAlpha*pitchA;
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
  if(bmpOK && (seq%2==0) && bmp.performReading()){
    pressure=bmp.pressure/100.0f;temp=bmp.temperature;
    if(pFiltered<=0)pFiltered=pressure;
    pFiltered=0.97f*pFiltered+0.03f*pressure;
    if(p0>0 && pFiltered>0)z=44330.0f*(1.0f-powf(pFiltered/p0,0.19029495f));
  }
  seq++;
  // USB bandwidth: 20Hz packets; timestamp micros rolls over naturally.
  if(seq%5==0){
    float hdg=wrap360(yaw/RAD+headingOffset);
    Serial.printf("D,%lu,%lu,%.4f,%.4f,%.4f,%.5f,%.5f,%.5f,%.3f,%.2f,%.2f,%.2f,%.2f,%d,%.3f,%.3f,%.3f,%.3f,%.3f,0\n",
      (unsigned long)seq,(unsigned long)now,ax,ay,az,gx,gy,gz,pressure,temp,roll/RAD,pitch/RAD,hdg,stationary,x,y,z,vx,vy);
  }
}
