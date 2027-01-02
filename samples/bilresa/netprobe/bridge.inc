#include <openthread/srp_server.h>
#include <openthread/srp_client.h>
#include <openthread/udp.h>
#include <openthread/message.h>
#include <ws2tcpip.h>
static otUdpSocket echoSocket{};
static otNetifAddress endpoint{};
static otSrpClientService svc{};
static SOCKET sock;
static sockaddr_in6 peer{};
static int received,returned;
void report(otInstance*a){
 int children=0,neighbors=0,hosts=0,services=0;
 otChildInfo ci{};otNeighborInfo ni{};otNeighborInfoIterator it=OT_NEIGHBOR_INFO_ITERATOR_INIT;
 for(int i=0;i<otThreadGetMaxAllowedChildren(a);i++)if(!otThreadGetChildInfoByIndex(a,i,&ci))children++;
 while(!otThreadGetNextNeighborInfo(a,&it,&ni))neighbors++;
 for(auto h=otSrpServerGetNextHost(a,nullptr);h;h=otSrpServerGetNextHost(a,h)){
  if(otSrpServerHostIsDeleted(h))continue;
  hosts++;
  for(auto s=otSrpServerHostGetNextService(h,nullptr);s;s=otSrpServerHostGetNextService(h,s))
   if(!otSrpServerServiceIsDeleted(s))services++;
 }
 printf("children=%d neighbors=%d SRPstate=%d hosts=%d services=%d\n",children,neighbors,otSrpServerGetState(a),hosts,services);
}
#include <openthread/border_router.h>
static otUdpSocket udp{};
static otMessageInfo dest{};
static uint64_t nextCheck;
static char label[128];
void initProbe(otInstance*a){
 report(a);
 otBorderRouterConfig config{};
 SuccessOrDie(otIp6PrefixFromString("fd4a:31ef:1983:55::/64",&config.mPrefix));
 config.mOnMesh=config.mStable=config.mSlaac=config.mPreferred=true;
 SuccessOrDie(otBorderRouterAddOnMeshPrefix(a,&config));
 SuccessOrDie(otBorderRouterRegister(a));
 SuccessOrDie(otIp6AddressFromString("fd4a:31ef:1983:55::8",&endpoint.mAddress));
 endpoint.mPrefixLength=64;endpoint.mValid=endpoint.mPreferred=true;
 SuccessOrDie(otIp6AddUnicastAddress(a,&endpoint));
 WSADATA ws;check(WSAStartup(MAKEWORD(2,2),&ws)==0);
 sock=socket(AF_INET6,SOCK_DGRAM,0);sockaddr_in6 lo{};lo.sin6_family=AF_INET6;lo.sin6_addr=in6addr_loopback;
 check(bind(sock,(sockaddr*)&lo,sizeof lo)==0);int len=sizeof lo;getsockname(sock,(sockaddr*)&lo,&len);
 u_long mode=1;ioctlsocket(sock,FIONBIO,&mode);
 SuccessOrDie(otUdpOpen(a,&udp,[](void*,otMessage*m,const otMessageInfo*i){
  if(!peer.sin6_port||i->mPeerPort!=dest.mPeerPort||memcmp(&i->mPeerAddr,&dest.mPeerAddr,16))return;
  uint8_t b[1440];int n=otMessageRead(m,otMessageGetOffset(m),b,sizeof b);
  sendto(sock,(char*)b,n,0,(sockaddr*)&peer,sizeof peer);
  if(!returned++)puts("RADIO_REPLY");
 },nullptr));
 otSockAddr local{};local.mPort=53142;SuccessOrDie(otUdpBind(a,&udp,&local,OT_NETIF_THREAD_INTERNAL));
 printf("PORT %d\n",ntohs(lo.sin6_port));
 otOperationalDatasetTlvs tlvs{};SuccessOrDie(otDatasetGetActiveTlvs(a,&tlvs));
 check(GetFileType(GetStdHandle(STD_OUTPUT_HANDLE))==FILE_TYPE_PIPE);
 printf("PRIVATE ");for(int j=0;j<tlvs.mLength;j++)printf("%02x",tlvs.mTlvs[j]);puts("");
}
void pump(otInstance*a){
 if(otPlatTimeGet()>nextCheck){
  nextCheck=otPlatTimeGet()+500000;
  static int count=0;if(++count%20==0)report(a);
  for(auto h=otSrpServerGetNextHost(a,nullptr);h;h=otSrpServerGetNextHost(a,h)){
   if(otSrpServerHostIsDeleted(h))continue;
   for(auto s=otSrpServerHostGetNextService(h,nullptr);s;s=otSrpServerHostGetNextService(h,s)){
    if(otSrpServerServiceIsDeleted(s)||!otSrpServerServiceMatchesServiceName(s,"_matter._tcp.default.service.arpa."))continue;
    uint8_t n=0;auto ips=otSrpServerHostGetAddresses(h,&n);if(!n)continue;
    auto name=otSrpServerServiceGetInstanceLabel(s);
    if(strcmp(name,label)){
     snprintf(label,sizeof label,"%s",name);
     dest.mPeerAddr=ips[0];dest.mPeerPort=otSrpServerServiceGetPort(s);
     for(int j=0;j<n;j++)if(!memcmp(&ips[j],&endpoint.mAddress,8)){dest.mPeerAddr=ips[j];dest.mSockAddr=endpoint.mAddress;break;}
     printf("SERVICE %s\n",label);
    }
   }
  }
 }
 if(!dest.mPeerPort)return;
 uint8_t b[1440];int len=sizeof peer;sockaddr_in6 from{};
 int n=recvfrom(sock,(char*)b,sizeof b,0,(sockaddr*)&from,&len);if(n<1)return;
 peer=from;auto m=otUdpNewMessage(a,nullptr);check(m);SuccessOrDie(otMessageAppend(m,b,n));
 auto e=otUdpSend(a,&udp,m,&dest);if(e){otMessageFree(m);printf("send error %s\n",otThreadErrorToString(e));}
 else if(!received++)puts("RADIO_SEND");
}
