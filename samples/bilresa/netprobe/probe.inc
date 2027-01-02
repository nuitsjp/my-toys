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
void initProbe(otInstance*a){
 report(a);
 char addr[64];otIp6AddressToString(otThreadGetMeshLocalEid(a),addr,64);
 printf("EID=%s\n",addr);
 SuccessOrDie(otIp6AddressFromString("fd4a:31ef:1983:55::8",&endpoint.mAddress));
 endpoint.mPrefixLength=64;endpoint.mValid=endpoint.mPreferred=true;
 SuccessOrDie(otIp6AddUnicastAddress(a,&endpoint));
 otSockAddr server{};server.mAddress=*otThreadGetMeshLocalEid(a);server.mPort=otSrpServerGetPort(a);
 printf("SRP port=%d\n",server.mPort);
 otSrpClientDisableAutoStartMode(a);
 SuccessOrDie(otSrpClientSetHostName(a,"nanoc6-probe"));
 SuccessOrDie(otSrpClientSetHostAddresses(a,otThreadGetMeshLocalEid(a),1));
 svc.mName="_matter._tcp";svc.mInstanceName="1111111111111111-0000000000000001";svc.mPort=5540;
 SuccessOrDie(otSrpClientAddService(a,&svc));
 SuccessOrDie(otSrpClientStart(a,&server));
 SuccessOrDie(otUdpOpen(a,&echoSocket,[](void *p,otMessage*m,const otMessageInfo *i){
  uint8_t b[128];int n=otMessageRead(m,otMessageGetOffset(m),b,sizeof b);
  auto r=otUdpNewMessage((otInstance*)p,nullptr);check(r);
  SuccessOrDie(otMessageAppend(r,b,n));otMessageInfo info{};info.mPeerAddr=i->mPeerAddr;info.mPeerPort=i->mPeerPort;info.mSockAddr=i->mSockAddr;
  SuccessOrDie(otUdpSend((otInstance*)p,&echoSocket,r,&info));
 },a));
 otSockAddr local{};local.mPort=5540;SuccessOrDie(otUdpBind(a,&echoSocket,&local,OT_NETIF_THREAD_INTERNAL));
 WSADATA ws;check(WSAStartup(MAKEWORD(2,2),&ws)==0);
 sock=socket(AF_INET6,SOCK_DGRAM,0);sockaddr_in6 lo{};lo.sin6_family=AF_INET6;lo.sin6_addr=in6addr_loopback;
 check(bind(sock,(sockaddr*)&lo,sizeof lo)==0);int len=sizeof lo;getsockname(sock,(sockaddr*)&lo,&len);
 u_long mode=1;ioctlsocket(sock,FIONBIO,&mode);
 otIp6SetReceiveCallback(a,[](otMessage*m,void*){
  uint8_t b[1280];int n=otMessageRead(m,0,b,sizeof b);otMessageFree(m);
  if(n>=48&&b[6]==17&&!memcmp(b+24,&endpoint.mAddress,16)&&peer.sin6_port){
   if(sendto(sock,(char*)b,n,0,(sockaddr*)&peer,sizeof peer)==n)returned++;
  }
 },nullptr);
 printf("Tunnel=%d\n",ntohs(lo.sin6_port));
}
void pump(otInstance*a){
 uint8_t b[1280];int len=sizeof peer;sockaddr_in6 from{};
 int n=recvfrom(sock,(char*)b,sizeof b,0,(sockaddr*)&from,&len);
 if(n<48||b[6]!=17||memcmp(b+8,&endpoint.mAddress,16)||memcmp(b+24,otThreadGetMeshLocalEid(a),16))return;
 unsigned port=b[42]*256+b[43];if(port!=53&&port!=5540)return;
 peer=from;received++;auto m=otIp6NewMessageFromBuffer(a,b,n,nullptr);check(m);
 auto e=otIp6Send(a,m);if(e)printf("send error %s\n",otThreadErrorToString(e));
}
