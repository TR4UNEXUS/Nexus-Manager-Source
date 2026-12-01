#pragma once
#include <cstdint>
#include <thread>
#include <filesystem>
#include <sys/random.h>
#include <arpa/inet.h>
#include <cstdlib>
#include <cassert>
#include <atomic>
#include <poll.h>
#include <unistd.h>
#include <vector>
using u32=uint32_t;using Result=int;
#define R_FAILED(x) ((x)!=0)
#define R_SUCCEEDED(x) ((x)==0)
enum {NifmServiceType_User};
inline void randomGet(void* out,size_t n){if(getrandom(out,n,0)!=static_cast<ssize_t>(n))abort();}
inline uint64_t randomGet64(){uint64_t v;randomGet(&v,8);return v;}
// libnx has one newlib socket device shared by clients, but BSD service
// handles have their own lifetime. Offset them so ordinary POSIX calls fail.
struct BsdInitConfig {u32 version=1,tcp_tx_buf_size{},tcp_rx_buf_size{},tcp_tx_buf_max_size{},tcp_rx_buf_max_size{};};
struct SocketInitConfig {u32 num_bsd_sessions=3,bsd_service_type=1;};
inline const BsdInitConfig* bsdGetDefaultInitConfig(){static const BsdInitConfig c;return &c;}
inline const SocketInitConfig* socketGetDefaultInitConfig(){static const SocketInitConfig c;return &c;}
inline bool hosversionAtLeast(unsigned major,unsigned,unsigned){return major<=23;}
#define MAKERESULT(m,d) ((d)*512+(m))
enum {Module_Libnx=345,Module_Kernel=1,LibnxError_OutOfMemory=12,KernelError_OutOfMemory=104};
inline thread_local int g_bsdErrno=0,g_bsdResult=0;
inline std::atomic_int bsd_refs{},bsd_fds{},memory_retries{},service_releases{};
inline std::atomic_bool socket_device{},fail_poll{};
inline constexpr int native_offset=65536;
inline int bsdInitialize(const BsdInitConfig* config,u32 count,u32 service){
    assert(count==3&&service==1&&config->version==9);
    if(config->tcp_rx_buf_size && getenv("NX_FIXTURE_SHORT_MEMORY")){++memory_retries;return MAKERESULT(Module_Libnx,LibnxError_OutOfMemory);}
    ++bsd_refs;return 0;
}
inline void bsdExit(){assert(bsd_refs.fetch_sub(1)>0);++service_releases;}
inline void otherSocketClientOpen(){assert(!socket_device.exchange(true));++bsd_refs;}
inline void otherSocketClientClose(){assert(socket_device.exchange(false));bsdExit();}
inline int nativeOpen(int fd){if(fd<0)return fd;++bsd_fds;return fd+native_offset;}
inline int osFd(int fd){assert(bsd_refs.load()>0&&fd>=native_offset);return fd-native_offset;}
inline int bsdSocket(int domain,int kind,int proto){return nativeOpen(::socket(domain,kind,proto));}
inline int bsdSetSockOpt(int fd,int level,int option,const void* value,socklen_t n){return ::setsockopt(osFd(fd),level,option,value,n);}
inline int bsdListen(int fd,int n){return ::listen(osFd(fd),n);}
inline int bsdClose(int fd){int rc=::close(osFd(fd));assert(!rc&&bsd_fds.fetch_sub(1)>0);return rc;}
inline int bsdShutdown(int fd,int how){return ::shutdown(osFd(fd),how);}
inline int bsdAccept(int fd,sockaddr* src,socklen_t* n){return nativeOpen(::accept(osFd(fd),src,n));}
inline auto bsdRecvFrom(int fd,void* buf,size_t len,int flags,sockaddr* src,socklen_t* n){return ::recvfrom(osFd(fd),buf,len,flags,src,n);}
inline auto bsdSendTo(int fd,const void* buf,size_t len,int flags,const sockaddr* dst,socklen_t n){return ::sendto(osFd(fd),buf,len,flags,dst,n);}
inline auto bsdSend(int fd,const void* buf,size_t len,int flags){return ::send(osFd(fd),buf,len,flags);}
inline auto bsdRecv(int fd,void* buf,size_t len,int flags){return ::recv(osFd(fd),buf,len,flags);}
inline int bsdPoll(pollfd* fds,nfds_t count,int timeout){
    if(fail_poll.exchange(false)){g_bsdErrno=EBADF;g_bsdResult=0;return -1;}
    std::vector<pollfd> os(fds,fds+count);for(auto& item:os)item.fd=osFd(item.fd);
    const auto rc=::poll(os.data(),count,timeout);g_bsdErrno=rc<0?errno:0;
    if(rc>=0)for(size_t i=0;i<count;i++)fds[i].revents=os[i].revents;return rc;
}
inline int nifmInitialize(int){return 0;}inline void nifmExit(){}
inline int nifmGetCurrentIpConfigInfo(u32* ip,u32* mask,u32*,u32*,u32*){*ip=inet_addr(getenv("NX_FIXTURE_IP"));*mask=inet_addr("255.255.240.0");return 0;}
struct Thread{std::thread worker;void(*fn)(void*){};};
inline int threadCreate(Thread* t,void(*fn)(void*),void*,void*,size_t,int,int){t->fn=fn;return 0;}
inline int threadStart(Thread* t){t->worker=std::thread(t->fn,nullptr);return 0;}
inline void threadWaitForExit(Thread* t){if(t->worker.joinable())t->worker.join();}
inline void threadClose(Thread*){}

inline int bsdBind(int fd,const sockaddr* address,socklen_t len){auto a=*reinterpret_cast<const sockaddr_in*>(address);a.sin_addr.s_addr=htonl(INADDR_LOOPBACK);return ::bind(osFd(fd),reinterpret_cast<sockaddr*>(&a),len);}
