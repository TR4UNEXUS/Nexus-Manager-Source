// SPDX-License-Identifier: GPL-3.0-or-later
#include "nexus/wifi_link.hpp"
#include "nexus/paired_activity.hpp"
#include "nexus/lifecycle.hpp"
#include "nexus/network_socket_config.hpp"
#include <cerrno>
#include "fs.hpp"
#include <switch.h>
#ifdef __SWITCH__
extern "C" {
#include <switch/services/bsd.h>
}
#endif
#include <mbedtls/ssl.h>
#include <mbedtls/x509_crt.h>
#include <mbedtls/pk.h>
#include <mbedtls/sha256.h>
#include <mbedtls/net_sockets.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <poll.h>
#include <unistd.h>
#include <array>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <memory>
#include <new>
#include <mutex>
#include <vector>

namespace nexus::wifi {
namespace {
using Clock=std::chrono::steady_clock;
constexpr unsigned Port=48732;
constexpr char Dir[]="/config/nexusmanager";
constexpr char Identity[]="sdmc:/config/nexusmanager/wifi-identity.bin";
constexpr char Peer[]="sdmc:/config/nexusmanager/wifi-paired.bin";
std::mutex state,io;
Thread worker{};bool launched{},loaded{};
std::atomic_bool quit{},running{},wanted{},serving{},paused{};
std::array<unsigned char,32> peer{};
bool paired{};std::string pin,device_tag,network_status;
Clock::time_point expires{},retry{},quiet_until{};int attempts{};
int active=-1;
std::string Hex(const unsigned char* p,size_t n){
    constexpr char digits[]="0123456789abcdef";std::string s;s.reserve(n*2);
    for(size_t i=0;i<n;++i){s+=digits[p[i]>>4];s+=digits[p[i]&15];}return s;
}
bool IsHex(std::string_view s,size_t n){return s.size()==n&&s.find_first_not_of("0123456789abcdef")==s.npos;}
std::vector<unsigned char> File(const char* path,size_t limit){
    std::vector<unsigned char> out;FILE* f=fopen(path,"rb");if(!f)return out;
    out.resize(limit+1);size_t n=fread(out.data(),1,out.size(),f);bool ok=!ferror(f)&&n<=limit;fclose(f);out.resize(ok?n:0);return out;
}
bool Save(const char* path,const void* data,size_t count){
    if(R_FAILED(fs::FsNativeSd().CreateDirectoryRecursively(Dir)))return false;
    std::string tmp=std::string(path)+".new";FILE* f=fopen(tmp.c_str(),"wb");if(!f)return false;
    bool ok=fwrite(data,1,count,f)==count&&!fflush(f)&&!fsync(fileno(f));ok=!fclose(f)&&ok;
    if(ok)ok=!rename(tmp.c_str(),path);if(!ok)unlink(tmp.c_str());return ok;
}
void Load(){
    if(loaded)return;auto saved=File(Peer,peer.size());paired=saved.size()==peer.size();
    if(paired)memcpy(peer.data(),saved.data(),peer.size());loaded=true;
}
int Random(void*,unsigned char* data,size_t n){randomGet(data,n);return 0;}
struct IdentityContext {
    mbedtls_pk_context key{};mbedtls_x509_crt cert{};mbedtls_ssl_config config{};
    IdentityContext(){mbedtls_pk_init(&key);mbedtls_x509_crt_init(&cert);mbedtls_ssl_config_init(&config);}
    ~IdentityContext(){mbedtls_ssl_config_free(&config);mbedtls_x509_crt_free(&cert);mbedtls_pk_free(&key);}
    bool Generate(){
        if(mbedtls_pk_setup(&key,mbedtls_pk_info_from_type(MBEDTLS_PK_ECKEY))||
           mbedtls_ecp_gen_key(MBEDTLS_ECP_DP_SECP256R1,mbedtls_pk_ec(key),Random,nullptr))return false;
        std::array<unsigned char,512> priv{};int k=mbedtls_pk_write_key_der(&key,priv.data(),priv.size());if(k<=0)return false;
        mbedtls_x509write_cert writer;mbedtls_x509write_crt_init(&writer);mbedtls_mpi serial;mbedtls_mpi_init(&serial);
        mbedtls_mpi_lset(&serial,1);mbedtls_x509write_crt_set_serial(&writer,&serial);
        mbedtls_x509write_crt_set_version(&writer,MBEDTLS_X509_CRT_VERSION_3);
        mbedtls_x509write_crt_set_md_alg(&writer,MBEDTLS_MD_SHA256);
        mbedtls_x509write_crt_set_subject_key(&writer,&key);mbedtls_x509write_crt_set_issuer_key(&writer,&key);
        const bool ready=!mbedtls_x509write_crt_set_subject_name(&writer,"CN=Nexus Switch")&&!mbedtls_x509write_crt_set_issuer_name(&writer,"CN=Nexus Switch")&&
            !mbedtls_x509write_crt_set_validity(&writer,"20200101000000","20991231235959");
        std::array<unsigned char,2048> pub{};int c=ready?mbedtls_x509write_crt_der(&writer,pub.data(),pub.size(),Random,nullptr):-1;
        mbedtls_mpi_free(&serial);mbedtls_x509write_crt_free(&writer);if(c<=0)return false;
        std::vector<unsigned char> data{static_cast<unsigned char>(k>>8),static_cast<unsigned char>(k)};
        data.insert(data.end(),priv.end()-k,priv.end());data.insert(data.end(),pub.end()-c,pub.end());
        return Save(Identity,data.data(),data.size())&&!mbedtls_x509_crt_parse_der(&cert,pub.data()+pub.size()-c,c);
    }
    bool Init(){
        auto data=File(Identity,4096);
        if(data.empty()){if(access(Identity,F_OK)==0||!Generate())return false;}
        else{
            size_t k=data.size()>=2?(data[0]<<8)|data[1]:0;
            if(!k||k+2>=data.size()||mbedtls_pk_parse_key(&key,data.data()+2,k,nullptr,0)||
               mbedtls_x509_crt_parse_der(&cert,data.data()+2+k,data.size()-2-k)||mbedtls_pk_check_pair(&cert.pk,&key))return false;
        }
        if(mbedtls_ssl_config_defaults(&config,MBEDTLS_SSL_IS_SERVER,MBEDTLS_SSL_TRANSPORT_STREAM,MBEDTLS_SSL_PRESET_DEFAULT))return false;
        mbedtls_ssl_conf_min_version(&config,MBEDTLS_SSL_MAJOR_VERSION_3,MBEDTLS_SSL_MINOR_VERSION_3);
        mbedtls_ssl_conf_rng(&config,Random,nullptr);
        if(mbedtls_ssl_conf_own_cert(&config,&cert,&key))return false;
        unsigned char digest[32];mbedtls_sha256_ret(cert.raw.p,cert.raw.len,digest,0);
        std::scoped_lock lock(state);device_tag=Hex(digest,sizeof(digest));return true;
    }
};
struct SocketInput {
    int fd;
    static constexpr size_t Capacity=64*1024;
    std::unique_ptr<unsigned char[]> buffer;
    size_t next{}, end{};
};
int SendSocket(void* p,const unsigned char* data,size_t n){int r=bsdSend(static_cast<SocketInput*>(p)->fd,data,n,0);return r>0?r:MBEDTLS_ERR_NET_SEND_FAILED;}
int ReadSocket(void* p,unsigned char* data,size_t n){
    auto& input=*static_cast<SocketInput*>(p);
    if (!n) return 0;
    if (!input.buffer) {
        int r=bsdRecv(input.fd,data,n,0);
        return r>=0?r:MBEDTLS_ERR_NET_RECV_FAILED;
    }
    // A TLS record header and its payload can arrive in one BSD service call.
    if (input.next==input.end) {
        int r=bsdRecv(input.fd,input.buffer.get(),SocketInput::Capacity,0);
        if (r<=0) return r==0?0:MBEDTLS_ERR_NET_RECV_FAILED;
        input.next=0; input.end=static_cast<size_t>(r);
    }
    const size_t count=std::min(n,input.end-input.next);
    std::memcpy(data,input.buffer.get()+input.next,count);
    input.next+=count;
    return static_cast<int>(count);
}
struct Tls {
    mbedtls_ssl_context ssl{};
    Tls(){mbedtls_ssl_init(&ssl);}~Tls(){mbedtls_ssl_free(&ssl);}
    bool SendAll(const void* data,size_t n){
        auto* p=static_cast<const unsigned char*>(data);while(n){int r=mbedtls_ssl_write(&ssl,p,std::min<size_t>(n,8192));if(r<=0)return false;p+=r;n-=r;}return true;
    }
    bool Line(std::string_view text){return SendAll(text.data(),text.size());}
    bool Header(std::string& s){char c;auto deadline=Clock::now()+std::chrono::seconds(6);
        while(s.size()<4096&&Clock::now()<deadline&&mbedtls_ssl_read(&ssl,reinterpret_cast<unsigned char*>(&c),1)==1){
            if(c=='\n')return true;if(static_cast<unsigned char>(c)<32&&c!='\t')return false;s+=c;
        }return false;
    }
};
void Serve(int fd,IdentityContext& identity){
    SocketInput transport{fd};Tls t;if(mbedtls_ssl_setup(&t.ssl,&identity.config))return;mbedtls_ssl_set_bio(&t.ssl,&transport,SendSocket,ReadSocket,nullptr);
    if(mbedtls_ssl_handshake(&t.ssl))return;std::string header;if(!t.Header(header))return;
    std::vector<std::string_view> parts;std::string_view rest=header;
    for(;;){auto tab=rest.find('\t');parts.push_back(rest.substr(0,tab));if(tab==rest.npos)break;rest.remove_prefix(tab+1);}
    if(parts.size()!=5||!IsHex(parts[1],64)){t.Line("DENIED\n");return;}
    std::array<unsigned char,32> digest{};mbedtls_sha256_ret(reinterpret_cast<const unsigned char*>(parts[1].data()),64,digest.data(),0);
    if(parts[0]=="PAIR"){
        bool ok=false;
        {std::scoped_lock lock(state);if(!paired&&!pin.empty()&&Clock::now()<expires&&attempts<5){
            ++attempts;if(pin==parts[2]&&Save(Peer,digest.data(),digest.size())){paired=true;peer=digest;pin.clear();ok=true;}
        }}
        t.Line(ok?"OK\n":"DENIED\n");return;
    }
    {std::scoped_lock lock(state);unsigned char diff=0;for(size_t i=0;i<peer.size();++i)diff|=peer[i]^digest[i];
        if(!paired||diff){t.Line("DENIED\n");return;}
        if(paused||Clock::now()<quiet_until){t.Line("PAUSED\n");return;}
    }
    if(!lifecycle::CanPoll()){t.Line("WAIT\n");return;}
    if(parts[0]=="HELLO"){
        if(!serving)wanted=true;
        t.Line(!serving?"WAIT\n":parts[2]=="queue1"?"OK QUEUE1\n":"OK\n");return;
    }
    std::unique_lock lease(io);
    if(!serving||!lifecycle::CanPoll()){t.Line("WAIT\n");return;}
    uint64_t size{};auto value=parts[3];auto end=std::from_chars(value.data(),value.data()+value.size(),size);
    if(end.ec!=std::errc{}||end.ptr!=value.data()+value.size()||size>(1ULL<<44)||parts[4].find('\0')!=parts[4].npos){t.Line("ERR\n");return;}
    if (parts[0]=="DIRECTFILE" && size>=1024*1024)
        transport.buffer.reset(new(std::nothrow) unsigned char[SocketInput::Capacity]);
    activity::Queue queue;
    auto argument=parts[2];
    if (!activity::ParseQueue(argument,queue)) { t.Line("ERR\n"); return; }
    const auto op=parts[0],path=parts[4];
    const auto operation=activity::Operation(op);
    const bool track=!operation.empty() && !((op=="PORTSD" || op=="PORTUSB") && path.ends_with("/NexusPort.ready"));
    auto& monitor=activity::Current();
    if (track) monitor.Begin(std::string(activity::DisplayName(op,path)),std::string(operation),queue,size);
    bool receiving=false,acknowledged=false;
    uint64_t received=0,pending=0;
    const auto read=[&](void* buf,size_t len)->int {
        int bytes=mbedtls_ssl_read(&t.ssl,static_cast<unsigned char*>(buf),len);
        if (receiving && bytes>0) {
            received+=bytes;pending+=bytes;
            if (received==static_cast<uint64_t>(bytes) || pending>=65536 || received>=size) { monitor.Advance(pending);pending=0; }
        }
        return bytes;
    };
    const auto send=[&](const void* buf,size_t len) {
        if (!t.SendAll(buf,len)) return false;
        if (track && op!="SAVEGET") {
            std::string_view response(static_cast<const char*>(buf),len);
            if (response=="READY\n") { receiving=true;monitor.Start(activity::Phase::Receiving); }
            else if (response=="CHECKING\n") monitor.Start(activity::Phase::Checking);
            else if (response=="OK\n") acknowledged=true;
        }
        return true;
    };
    const auto verb=op=="GAME" && argument=="card1" ? std::string_view("GAMECARD") :
        op=="REQUEST" && argument=="review1" ? std::string_view("REQUESTREVIEW") : op;
    const bool handled=Transfer(verb,path,size,read,send);
    if (track) {
        if (pending) monitor.Advance(pending);
        monitor.End(handled && (acknowledged || op=="SAVEGET"));
    }
    if (!handled) t.Line("ERR\n");
}
// Keep the listener's descriptors in the BSD service, outside the temporary
// newlib socket device used by curl, FTP and the network browser. libnx
// reference-counts bsdInitialize/bsdExit across all of these clients.
Result OpenListenerNetwork(){
    auto defaults=*bsdGetDefaultInitConfig();
    // Match socketSelectVersion in the libnx used to build Manager. The first
    // BSD client sets the configuration shared by subsequent socket clients.
    defaults.version=1;
    for(const auto major:{3,4,5,6,8,9,13,16}){
        if(!hosversionAtLeast(major,0,0))break;
        ++defaults.version;
    }
    const auto fast=network::TransferSocketConfig(defaults);
    const auto& socket_defaults=*socketGetDefaultInitConfig();
    auto open=[&](const BsdInitConfig& config){
        return bsdInitialize(&config,socket_defaults.num_bsd_sessions,socket_defaults.bsd_service_type);
    };
    auto rc=open(fast);
    if(rc==MAKERESULT(Module_Libnx,LibnxError_OutOfMemory)||rc==MAKERESULT(Module_Kernel,KernelError_OutOfMemory))
        rc=open(defaults);
    return rc;
}
int Bound(int kind){
    int fd=bsdSocket(AF_INET,kind,0);if(fd<0)return -1;int yes=1;bsdSetSockOpt(fd,SOL_SOCKET,SO_REUSEADDR,&yes,sizeof(yes));
    sockaddr_in addr{};addr.sin_family=AF_INET;addr.sin_port=htons(Port);addr.sin_addr.s_addr=htonl(INADDR_ANY);
    if(bsdBind(fd,reinterpret_cast<sockaddr*>(&addr),sizeof(addr))<0||(kind==SOCK_STREAM&&bsdListen(fd,3)<0)){bsdClose(fd);return -1;}return fd;
}
void Worker(void*){
    auto run=[](){
        if(R_FAILED(OpenListenerNetwork()))return;
        struct Net {bool nifm{};~Net(){if(nifm)nifmExit();bsdExit();}} net;
        if(R_FAILED(nifmInitialize(NifmServiceType_User)))return;net.nifm=true;
        IdentityContext identity;if(!identity.Init())return;
        int udp=Bound(SOCK_DGRAM),tcp=Bound(SOCK_STREAM);if(udp<0||tcp<0){if(udp>=0)bsdClose(udp);if(tcp>=0)bsdClose(tcp);return;}
        {std::scoped_lock lock(state);network_status.clear();}
        auto next=Clock::time_point{};u32 ip=0,mask=0;
        while(!quit){
            {std::scoped_lock lock(state);if(!paired&&(pin.empty()||Clock::now()>=expires||attempts>=5))break;}
            if(Clock::now()>=next){u32 gw{},d1{},d2{};if(R_FAILED(nifmGetCurrentIpConfigInfo(&ip,&mask,&gw,&d1,&d2)))ip=mask=0;next=Clock::now()+std::chrono::seconds(3);}
            pollfd fds[]={{udp,POLLIN,0},{tcp,POLLIN,0}};
            const int ready=bsdPoll(fds,2,250);
            if(ready<0){if(R_SUCCEEDED(g_bsdResult)&&g_bsdErrno==EINTR)continue;break;}
            if(!ready)continue;
            if((fds[0].revents|fds[1].revents)&(POLLERR|POLLHUP|POLLNVAL))break;
            for(int i=0;i<2;++i)if(fds[i].revents&POLLIN){
                sockaddr_in src{};socklen_t len=sizeof(src);char probe[128]{};
                int value=i?bsdAccept(tcp,reinterpret_cast<sockaddr*>(&src),&len):bsdRecvFrom(udp,probe,sizeof(probe),0,reinterpret_cast<sockaddr*>(&src),&len);
                if(value<0)continue;
                const bool local=ip&&mask&&(ip&mask)==(src.sin_addr.s_addr&mask)&&lifecycle::CanPoll();
                if(!i){std::string_view query(probe,value);constexpr std::string_view prefix="NXDISC1 ";
                    if(local&&query.starts_with(prefix)&&IsHex(query.substr(prefix.size()),32)){
                        std::string reply;
                        {std::scoped_lock lock(state);if(paired||(!pin.empty()&&Clock::now()<expires&&attempts<5))reply="NXSW1 "+std::string(query.substr(prefix.size()))+" "+device_tag;}
                        if(!reply.empty())bsdSendTo(udp,reply.data(),reply.size(),0,reinterpret_cast<sockaddr*>(&src),len);
                    }
                }else{
                    if(local){timeval timeout{5,0};bsdSetSockOpt(value,SOL_SOCKET,SO_RCVTIMEO,&timeout,sizeof(timeout));bsdSetSockOpt(value,SOL_SOCKET,SO_SNDTIMEO,&timeout,sizeof(timeout));
                        {std::scoped_lock lock(state);active=value;}Serve(value,identity);{std::scoped_lock lock(state);active=-1;}
                    }bsdClose(value);
                }
            }
        }bsdClose(tcp);bsdClose(udp);
    };
    run();{std::scoped_lock lock(state);network_status="Wi-Fi unavailable. Check the connection and try again.";device_tag.clear();}running=false;
}
}
bool Paired(){std::scoped_lock lock(state);Load();return paired;}
void Poll(){
    std::scoped_lock lock(state);Load();if(launched&&!running){threadWaitForExit(&worker);threadClose(&worker);launched=false;}
    if(launched||(!paired&&(pin.empty()||Clock::now()>=expires))||Clock::now()<retry||!lifecycle::CanPoll())return;
    retry=Clock::now()+std::chrono::seconds(8);quit=false;
    if(R_FAILED(threadCreate(&worker,Worker,nullptr,nullptr,192*1024,0x31,-2)))return;
    running=true;launched=R_SUCCEEDED(threadStart(&worker));if(!launched){running=false;threadClose(&worker);}
}
bool BeginPairing(){std::scoped_lock lock(state);Load();if(paired)return false;
    char value[9];snprintf(value,sizeof(value),"%06u",unsigned(randomGet64()%1000000));pin=value;attempts=0;
    expires=Clock::now()+std::chrono::minutes(3);network_status.clear();return true;}
void CancelPairing(){std::scoped_lock lock(state);pin.clear();}
bool Forget(){std::scoped_lock lock(state);if(unlink(Peer)&&errno!=ENOENT)return false;
    paired=false;peer.fill(0);pin.clear();wanted=false;return true;}
std::string PairingHint(){std::scoped_lock lock(state);
    if(paired)return "Paired. Open Nexus Manager on your PC to connect automatically.";
    if(pin.empty()||Clock::now()>=expires||attempts>=5)return "Choose Pair a PC to connect automatically over Wi-Fi.";
    if(device_tag.empty())return network_status.empty()?"Starting Wi-Fi pairing...":network_status;
    return "Switch ID "+device_tag.substr(0,8)+"   |   Pairing code "+pin+"\nOn PC, choose Find Switch and select the matching Switch ID.";
}
bool WantsLibrary(){return wanted.exchange(false);}
void SetServing(bool value){serving=value;if(value)wanted=false;}
void PauseReconnect(bool pause){paused=pause;wanted=false;}
void StopAcceptingTransfers(){
    if(!serving.exchange(false))return;
    {std::scoped_lock lock(state);quiet_until=Clock::now()+std::chrono::seconds(20);if(active>=0)bsdShutdown(active,SHUT_RDWR);}
}
void CloseLibrary(){std::scoped_lock finished(io);}
void Shutdown(){
    StopAcceptingTransfers();CloseLibrary();quit=true;{std::scoped_lock lock(state);if(active>=0)bsdShutdown(active,SHUT_RDWR);}
    if(launched){threadWaitForExit(&worker);threadClose(&worker);launched=false;}running=false;
}
}

