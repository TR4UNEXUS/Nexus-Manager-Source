#include "nexus/wifi_link.hpp"
#include "nexus/paired_activity.hpp"
#include <switch.h>
#include <iostream>
#include <filesystem>
#include <chrono>
#include <thread>
using namespace nexus::wifi;
bool nexus::wifi::Transfer(std::string_view verb,std::string_view path,uint64_t size,const Read& read,const Send& send){
 auto line=[&](std::string s){return send(s.data(),s.size());};
 if(verb=="LIB" && path=="library.tsv"){std::string data="NXREMOTE1\t00000000000000000000000000000001\n";return line("DATA "+std::to_string(data.size())+"\n"+data);}
 if(verb=="LIST"){std::string data="D\t0\tDemo folder\n";return line("DATA "+std::to_string(data.size())+"\n"+data);}
 if(verb=="GAME"&&path=="sample.nsp"&&size==8192){if(!line("READY\n"))return false;char buf[512];while(size){int n=read(buf,std::min<uint64_t>(size,sizeof(buf)));if(n<=0)return false;for(int i=0;i<n;i++)if(buf[i]!='N')return false;size-=n;}return line("OK\n");}return false;
}
int main(int argc,char** argv){
 if(argc!=2)return 2;std::filesystem::current_path(argv[1]);if(Paired())otherSocketClientOpen();else BeginPairing();Poll();
 for(int i=0;i<120;i++){auto hint=PairingHint();if(Paired()||hint.starts_with("Switch ID"))break;std::this_thread::sleep_for(std::chrono::milliseconds(100));}
 std::cout<<PairingHint().substr(0,PairingHint().find('\n'))<<std::endl;
 std::atomic_bool done{};
 std::thread control([&]{
    std::string s;
    while(std::getline(std::cin,s)){
        if(s=="updater-finished"){otherSocketClientClose();assert(bsd_refs==1);std::cout<<"released socket device"<<std::endl;}
        if(s=="progress"){
            auto file=activity::Current().Read();
            std::cout<<file.name<<" "<<file.queue.Label()<<" "<<file.bytes<<"/"<<file.size<<std::endl;
        }
        if(s=="updater-open"){otherSocketClientOpen();std::cout<<"opened socket device"<<std::endl;}
        if(s=="poll-error"){
            const auto previous=service_releases.load();fail_poll=true;
            for(unsigned i=0;service_releases==previous && i<300;++i)std::this_thread::sleep_for(std::chrono::milliseconds(10));
            assert(service_releases>previous);
            std::cout<<"listener released"<<std::endl;
        }
        if(s=="forget")Forget();
        if(s=="exit")break;
    }
    done=true;
 });
 while(!done){Poll();if(WantsLibrary())SetServing(true);std::this_thread::sleep_for(std::chrono::milliseconds(50));}
 control.join();Shutdown();assert(bsd_fds==0&&bsd_refs==int(socket_device.load()));
 if(socket_device)otherSocketClientClose();
 assert(!getenv("NX_FIXTURE_SHORT_MEMORY")||memory_retries.load()>0);
}

