#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <chrono>
#include <vector>
#include <map>
#include <algorithm>
#include <openthread/instance.h>
#include <openthread/ip6.h>
#include <openthread/thread.h>
#include <openthread/thread_ftd.h>
#include <openthread/link.h>
#include <openthread/dataset_ftd.h>
#include <openthread/tasklet.h>
#include <openthread/platform/entropy.h>
#include <openthread/platform/misc.h>
#include <openthread/platform/settings.h>
#include <openthread/platform/time.h>
#include <openthread/platform/alarm-milli.h>
#include <openthread/platform/alarm-micro.h>
#include <openthread/platform/logging.h>
#include "lib/spinel/radio_spinel.hpp"
#include "lib/hdlc/hdlc.hpp"
#define IgnoreError WinIgnoreError
#include <winsock2.h>
#include <windows.h>
#undef IgnoreError
#include <bcrypt.h>
#include <dpapi.h>
using namespace ot::Spinel;
static RadioSpinel radio;
static SpinelDriver driver;
RadioSpinel& GetRadioSpinel(){return radio;}
#define SuccessOrDie(x) do{otError e_=(x);if(e_){fprintf(stderr,"%s: %s\n",#x,otThreadErrorToString(e_));exit(2);}}while(0)
#include "radio.inc"
void check(bool ok){if(!ok){fprintf(stderr,"Win32: %lu\n",GetLastError());exit(3);}}
uint64_t otPlatTimeGet(){return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();}
uint16_t otPlatTimeGetXtalAccuracy(){return 100;}
uint32_t otPlatAlarmMilliGetNow(){return otPlatTimeGet()/1000;}
uint32_t otPlatAlarmMicroGetNow(){return otPlatTimeGet();}
struct Alarm{bool on;uint32_t target;} ms,us;
void otPlatAlarmMilliStartAt(otInstance*,uint32_t t,uint32_t dt){ms={true,t+dt};}
void otPlatAlarmMilliStop(otInstance*){ms.on=false;}
void otPlatAlarmMicroStartAt(otInstance*,uint32_t t,uint32_t dt){us={true,t+dt};}
void otPlatAlarmMicroStop(otInstance*){us.on=false;}
void otTaskletsSignalPending(otInstance*){}
void otPlatReset(otInstance*){exit(4);}
otPlatResetReason otPlatGetResetReason(otInstance*){return OT_PLAT_RESET_REASON_POWER_ON;}
otError otPlatEntropyGet(uint8_t *p,uint16_t n){return BCryptGenRandom(nullptr,p,n,BCRYPT_USE_SYSTEM_PREFERRED_RNG)==0?OT_ERROR_NONE:OT_ERROR_FAILED;}
void otPlatLog(otLogLevel level,otLogRegion,const char *fmt,...){
 if(level>OT_LOG_LEVEL_WARN)return;
 va_list ap; va_start(ap,fmt);vfprintf(stderr,fmt,ap);va_end(ap);fputc(10,stderr);
}
struct Com:SpinelInterface{
 HANDLE h;
 ReceiveFrameCallback cb; void *ctx; RxFrameBuffer *buf;
 ot::Hdlc::Decoder decoder;
 otRcpInterfaceMetrics metrics{};
 otError Init(ReceiveFrameCallback f,void *p,RxFrameBuffer &b) override {
  h=CreateFileA("\\\\.\\COM8",GENERIC_READ|GENERIC_WRITE,0,nullptr,OPEN_EXISTING,0,nullptr);
  check(h!=INVALID_HANDLE_VALUE);
  DCB d{};d.DCBlength=sizeof(d);check(BuildCommDCBA("baud=460800 parity=n data=8 stop=1 dtr=off rts=off",&d));check(SetCommState(h,&d));
  COMMTIMEOUTS to{MAXDWORD,0,0,0,2000};check(SetCommTimeouts(h,&to));PurgeComm(h,PURGE_RXCLEAR);
  cb=f;ctx=p;buf=&b;
  decoder.Init(b,[](void *p,otError e){auto &c=*static_cast<Com*>(p);if(!e){c.metrics.mRxFrameCount++;c.cb(c.ctx);}else c.buf->DiscardFrame();},this);
  return OT_ERROR_NONE;
 }
 void Deinit() override{CloseHandle(h);}
 otError SendFrame(const uint8_t *p,uint16_t n) override{
  FrameBuffer<4096> b;ot::Hdlc::Encoder enc(b);
  SuccessOrDie(enc.BeginFrame());SuccessOrDie(enc.Encode(p,n));SuccessOrDie(enc.EndFrame());
  DWORD m;check(WriteFile(h,b.GetFrame(),b.GetLength(),&m,nullptr)&&m==b.GetLength());metrics.mTxFrameCount++;return OT_ERROR_NONE;
 }
 void Process(const void*) override{uint8_t b[2048];DWORD n;check(ReadFile(h,b,sizeof b,&n,nullptr));if(n)decoder.Decode(b,n);}
 otError WaitForFrame(uint64_t t) override{
  auto count=metrics.mRxFrameCount;auto deadline=otPlatTimeGet()+t;
  do{Process(nullptr);if(count!=metrics.mRxFrameCount)return OT_ERROR_NONE;Sleep(1);}while(otPlatTimeGet()<deadline);
  return OT_ERROR_RESPONSE_TIMEOUT;
 }
 void UpdateFdSet(void*) override{}
 uint32_t GetBusSpeed()const override{return 460800;}
 otError HardwareReset() override{return OT_ERROR_NOT_IMPLEMENTED;}
 const otRcpInterfaceMetrics *GetRcpInterfaceMetrics()const override{return &metrics;}
} com;
using Bytes=std::vector<uint8_t>;
std::map<uint16_t,std::vector<Bytes>> store;
const char *file="thread.dpapi";
void persist(){
 Bytes b{1};
 for(auto &it:store)for(auto &v:it.second){
  uint16_t hdr[]={it.first,(uint16_t)v.size()};
  b.insert(b.end(),(uint8_t*)hdr,(uint8_t*)(hdr+2));b.insert(b.end(),v.begin(),v.end());
 }
 DATA_BLOB in{(DWORD)b.size(),b.data()},out{};
 check(CryptProtectData(&in,L"NanoC6 Thread",nullptr,nullptr,nullptr,CRYPTPROTECT_UI_FORBIDDEN,&out));
 auto f=fopen("new.dpapi","wb");check(f&&fwrite(out.pbData,1,out.cbData,f)==out.cbData&&fclose(f)==0);
 LocalFree(out.pbData);
 check(MoveFileExA("new.dpapi",file,MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH));
}
void otPlatSettingsInit(otInstance*,const uint16_t*,uint16_t){
 auto f=fopen(file,"rb");if(!f){check(errno==ENOENT);return;}
 fseek(f,0,SEEK_END);Bytes b(ftell(f));rewind(f);check(fread(b.data(),1,b.size(),f)==b.size());fclose(f);
 DATA_BLOB in{(DWORD)b.size(),b.data()},out{};
 check(CryptUnprotectData(&in,nullptr,nullptr,nullptr,nullptr,CRYPTPROTECT_UI_FORBIDDEN,&out));
 check(out.cbData&&out.pbData[0]==1);
 for(size_t i=1;i<out.cbData;){
  uint16_t hdr[2];check(i+4<=out.cbData);memcpy(hdr,out.pbData+i,4);i+=4;
  check(i+hdr[1]<=out.cbData);store[hdr[0]].emplace_back(out.pbData+i,out.pbData+i+hdr[1]);i+=hdr[1];
 }
 LocalFree(out.pbData);
}
void otPlatSettingsDeinit(otInstance*){}
void otPlatSettingsWipe(otInstance*){store.clear();persist();}
otError otPlatSettingsGet(otInstance*,uint16_t k,int i,uint8_t *p,uint16_t *n){
 if(i<0||i>=store[k].size())return OT_ERROR_NOT_FOUND;
 auto &v=store[k][i];if(n){if(p)memcpy(p,v.data(),std::min<size_t>(*n,v.size()));*n=v.size();}return OT_ERROR_NONE;
}
otError otPlatSettingsAdd(otInstance*,uint16_t k,const uint8_t *p,uint16_t n){
 store[k].emplace_back(p,p+n);persist();return OT_ERROR_NONE;
}
otError otPlatSettingsSet(otInstance *a,uint16_t k,const uint8_t *p,uint16_t n){
 store[k].clear();return otPlatSettingsAdd(a,k,p,n);
}
otError otPlatSettingsDelete(otInstance*,uint16_t k,int i){
 auto &v=store[k];if(v.empty())return OT_ERROR_NOT_FOUND;
 if(i==-1)v.clear();else if(i>=0&&i<v.size())v.erase(v.begin()+i);else return OT_ERROR_NOT_FOUND;
 persist();return OT_ERROR_NONE;
}
#include "probe.inc"
int main(){
 setbuf(stdout,nullptr);
 spinel_iid_t iid=0;
 if(driver.Init(com,true,&iid,1)!=OT_COPROCESSOR_RCP)return 5;
 printf("RCP %s\n",driver.GetVersion());
 RadioSpinelCallbacks cb{};
 cb.mEnergyScanDone=otPlatRadioEnergyScanDone;
 cb.mBusLatencyChanged=otPlatRadioBusLatencyChanged;
 cb.mReceiveDone=otPlatRadioReceiveDone;
 cb.mTransmitDone=otPlatRadioTxDone;
 cb.mTxStarted=otPlatRadioTxStarted;
 radio.SetCallbacks(cb);
 radio.Init(false,true,&driver,OT_RADIO_CAPS_TRANSMIT_SEC|OT_RADIO_CAPS_TRANSMIT_TIMING|OT_RADIO_CAPS_ACK_TIMEOUT|OT_RADIO_CAPS_TRANSMIT_RETRIES|OT_RADIO_CAPS_CSMA_BACKOFF,true);
 auto a=otInstanceInitSingle();check(a);
 printf("Host %s\n",otGetVersionString());
 otOperationalDataset ds{};
 if(!otDatasetIsCommissioned(a)){
  SuccessOrDie(otDatasetCreateNewNetwork(a,&ds));
  SuccessOrDie(otDatasetSetActive(a,&ds));puts("Created new dataset");
 }else puts("Restored dataset");
 SuccessOrDie(otDatasetGetActive(a,&ds));
 printf("network=%s channel=%u pan=%04x extpan=",ds.mNetworkName.m8,ds.mChannel,ds.mPanId);
 for(auto b:ds.mExtendedPanId.m8)printf("%02x",b);puts("");
 SuccessOrDie(otIp6SetEnabled(a,true));SuccessOrDie(otThreadSetEnabled(a,true));
 otSrpServerSetEnabled(a,true);bool ready=false,started=false;uint64_t start=otPlatTimeGet(),leader=0;int last=-1;
 while(otPlatTimeGet()-start<60000000){
  otTaskletsProcess(a);driver.Process(nullptr);radio.Process(nullptr);
  if(ms.on && int32_t(otPlatAlarmMilliGetNow()-ms.target)>=0){ms.on=false;otPlatAlarmMilliFired(a);}
  int role=otThreadGetDeviceRole(a);
  if(role!=last){printf("%llu ms role=%s\n",(otPlatTimeGet()-start)/1000,otThreadDeviceRoleToString((otDeviceRole)role));last=role;leader=role==OT_DEVICE_ROLE_LEADER?otPlatTimeGet():0;}
  if(leader&&!started&&otPlatTimeGet()-leader>6000000&&otSrpServerGetState(a)==OT_SRP_SERVER_STATE_RUNNING){started=true;initProbe(a);}
  if(started){
   if(!ready&&svc.mState==OT_SRP_CLIENT_ITEM_STATE_REGISTERED){ready=true;report(a);puts("REGISTERED");}
   pump(a);
   if(returned>=6)break;
  }
  if(!otTaskletsArePending(a))Sleep(1);
 }
 report(a);printf("injected=%d returned=%d state=%d\n",received,returned,svc.mState);
 if(started){otSrpClientStop(a);SuccessOrDie(otUdpClose(a,&echoSocket));closesocket(sock);}
 otSrpServerSetEnabled(a,false);
 auto c=otLinkGetCounters(a);
 printf("IPv6=%d RLOC16=%04x partition=%08x tx=%u tx_abort=%u rx=%u spinel_tx=%llu spinel_rx=%llu\n",otIp6IsEnabled(a),otThreadGetRloc16(a),otThreadGetPartitionId(a),c->mTxTotal,c->mTxErrAbort,c->mRxTotal,com.metrics.mTxFrameCount,com.metrics.mRxFrameCount);
 bool ok=leader&&ready&&returned>=6;
 SuccessOrDie(otThreadSetEnabled(a,false));SuccessOrDie(otIp6SetEnabled(a,false));otInstanceFinalize(a);driver.Deinit();return ok?0:6;
}
