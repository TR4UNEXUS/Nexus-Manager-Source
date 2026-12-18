// SPDX-License-Identifier: GPL-3.0-or-later
// Exercise the paired job with the console mount, UI and registration services replaced.
#include "nexus/direct_play_library.hpp"
#include "nexus/pc_scan.hpp"
#include "nexus/network_location_core.hpp"
#include "nexus/network_play_route.hpp"
#include <cassert>
#include <charconv>
#include <cstdio>
#include <iostream>
#include <memory>
#include <mutex>
using Result=std::uint32_t;
using u64=std::uint64_t;
#define R_TRY(expr) do{auto rc_=(expr);if(rc_)return rc_;}while(false)
#define R_UNLESS(test,rc) do{if(!(test))return (rc);}while(false)
#define R_FAILED(rc) ((rc)!=0)
struct Sha256Context{std::uint8_t bytes[32]{};size_t pos{};};
void sha256ContextCreate(Sha256Context*){}
void sha256ContextUpdate(Sha256Context* s,const void* p,size_t size){
    for(size_t i=0;i<size;++i)s->bytes[(s->pos++)%32]^=static_cast<const unsigned char*>(p)[i];
}
void sha256ContextGetHash(Sha256Context* s,unsigned char* out){std::memcpy(out,s->bytes,32);}
namespace nexus {
namespace sdnet {bool support=true;bool Supported(){return support;}}
constexpr Result Invalid=2,Unavailable=3;
struct Client{Result Check(u64 generation){return generation==9?0:Unavailable;}};
}
namespace sphaira::nexusapp::exchange {
int refreshed{};
Result PrepareConnection(void*,u64){++refreshed;return 0;}
}
namespace sphaira::devoptab {
using namespace nexus::files;
using Connection=nexus::network::Connection;
using DirectLibrary=nexus::direct_play::Library;
struct ProgressBox {Result ShouldExitResult(){return 0;}};
enum class Purpose {DirectPlay};
struct Session{
    Connection connection;std::string name,protocol;Purpose purpose{};bool paired_explorer{};u64 usb_generation{};
    Result Open(std::string*){return 0;}
};
using SessionPtr=std::shared_ptr<Session>;
Connection smb{"Family","SMB","nas","games/allowed","reader","domain"},nfs{"Other","NFS","nas2","/exports/Games"};
std::vector<Connection> Load(){return {smb,nfs};}
bool have_password=true;
bool ReadSavedPassword(const Connection& c,std::string& pass){assert(c.name=="Family");pass="test-only";return have_password;}
Result MountLocation(SessionPtr s,const Connection& c,const std::string& pass,std::string&){
    assert(s->paired_explorer && (c.protocol=="SMB"?pass=="test-only":pass.empty()));return 0;
}
std::string visited;
struct CopyIO{
    CopyIO(SessionPtr,ProgressBox*,u64=0){}
    Result Check(){return 0;}
    Result List(bool usb,const std::string& path,std::vector<std::string>& names){
        assert(!usb);visited=path;names={"My Game","base.nsp","notes.txt",".private","../escape"};return 0;
    }
    Result Stat(bool usb,const std::string& path,Entry& entry,bool& exists){
        assert(!usb);exists=true;entry.directory=Leaf(path)=="My Game";
        if(path.ends_with(".xci"))entry.size=8192;
        return 0;
    }
};
Result ReadDirectFolder(SessionPtr,const std::string& path,ProgressBox*,DirectLibrary& lib,std::string&){
    visited=path;
    assert(lib.Add({path+"/base.nsp",1024},{{42,42,0,0x80}},"Test game"));
    assert(lib.Add({path+"/old.nsp",1024},{{42,43,1,0x81}},"Test game"));
    assert(lib.Add({path+"/new.nsp",1024},{{42,43,2,0x81}},"Test game"));
    assert(lib.Add({path+"/dlc.nsp",1024},{{42,44,0,0x82}},"Test game"));
    lib.skipped.emplace_back("compressed.nsz\nPrepare this file first");return 0;
}
Result ConvertOnNas(SessionPtr,ProgressBox*,const Entry&,std::string&){return nexus::Unavailable;}
std::string PartSummary(const nexus::direct_play::Game&){return "Base + update + 1 DLC";}
int linked=0;
Result LinkRemoteParts(SessionPtr session,CopyIO&,ProgressBox*,const std::vector<Entry>& parts,u64 id,std::string&,bool sd,nexus::pcscan::Plan* plan=nullptr){
    assert(sd?session->usb_generation==0:session->usb_generation==9);
    if(plan){
        assert(id==42 && parts.size()==1 && parts[0].size==8192 && plan->fingerprints.size()==1);
        assert(parts[0].path==(sd?"/allowed/Sub/Test @ 1.xci":"/Sub/Test @ 1.xci"));
        ++linked;return 0;
    }
    assert(id==42 && parts.size()==3);
    for(const auto& entry:parts)assert(!entry.path.ends_with("old.nsp"));
    ++linked;return 0;
}
#define NEXUS_NETWORK_DIRECT_PLAY
#include "../sphaira/source/nexus/paired_network_explorer.inc"
void Test(){
    ProgressBox p;std::string detail;auto run=[&](char n,const std::string& cmd,u64 gen=9){
        return RunNetworkExplorer(&p,std::string(32,n)+"|"+cmd,gen,detail);
    };
    assert(run('a',"NASROOTS|")==0);
    auto roots=NetworkReport(std::string(32,'a'));
    assert(roots.find("\tSMB\tFamily")!=roots.npos&&roots.find("\tNFS\tOther")!=roots.npos);
    assert(roots.find("reader")==roots.npos&&roots.find("test-only")==roots.npos);
    const auto profile=ProfileKey(smb),other=ProfileKey(nfs);
    assert(run('b',"NASDIR|"+profile+"/")==0 && visited=="/allowed");
    auto dirs=NetworkReport(std::string(32,'b'));
    assert(dirs.find("D\tMy Game")!=dirs.npos && dirs.find("F\tbase.nsp")!=dirs.npos);
    assert(dirs.find("escape")==dirs.npos && dirs.find("notes")==dirs.npos);
    assert(run('c',"NASDIR|"+profile+"/../another")!=0);
    assert(run('c',"NASDIR2|"+profile+"/")==0);
    auto files=NetworkReport(std::string(32,'c'));
    assert(files.find("F\tnotes.txt\t0\n")!=files.npos && files.find("escape")==files.npos);
    assert(run('c',"NASDIR2|"+profile+"/../another")!=0);
    assert(run('d',"NASDIR|"+other+"/Sub")==0 && visited=="/Sub");
    have_password=false;assert(run('e',"NASSCAN|"+profile+"/My Game")!=0);have_password=true;
    assert(run('f',"NASSCAN|"+profile+"/My Game")==0 && visited=="/allowed/My Game");
    auto games=NetworkReport(std::string(32,'f'));
    assert(games.find("G\t000000000000002A\tTest game\tBase + update + 1 DLC")!=games.npos);
    assert(games.find("S\tcompressed.nsz Prepare this file first")!=games.npos);
    const auto link="NASLINK|"+std::string(32,'f')+"|000000000000002A";
    assert(run('a',link,10)!=0 && !linked);
    assert(run('b',link)==0 && linked==1);
    assert(run('a',link+"|SD",0)==0 && linked==2);
    nexus::sdnet::support=false;
    assert(run('a',link+"|SD",0)!=0 && linked==2);
    ClearPairedNetwork();assert(NetworkReport(std::string(32,'b')).empty());
    assert(run('c',link)!=0 && linked==2);
    const std::string row="8192\t"+std::string(64,'f')+"\tTest @ 1.xci\n";
    auto plan="NASPLAN|"+profile+"\t/Sub\t000000000000002A\tSD\n";
    assert(run('a',plan+row)!=0 && linked==2);
    nexus::sdnet::support=true;
    assert(run('a',plan+row,0)==0 && linked==3);
    assert(run('a',"NASPLAN|"+other+"\t/Sub\t000000000000002A\tUSB\n"+row)==0 && linked==4);
    for(std::string bad:{"../wrong.xci","/base.xci","base.nsz","a\\b.xci","a/./base.xci","$tmp/base.xci","x\t.xci"})
        assert(run('b',plan+"8192\t"+std::string(64,'c')+"\t"+bad+"\n")!=0);
    assert(run('c',plan+row+row)!=0 && run('d',plan+"9"+row)!=0 && linked==4);
    assert(!sphaira::nexusapp::exchange::refreshed);
    assert(run('a',"NASFINISH|")==0 && sphaira::nexusapp::exchange::refreshed==1);
    auto& mail=nexus::pcscan::mailbox;
    const std::string nonce(32,'c'),token(16,'a'),hash(64,'b');
    nexus::pcscan::ResultPair result;
    assert(mail.Begin(nonce,token,7,1048576,4194304,9999));
    assert(mail.Status(nonce)=="HASH "+token+" 7 1048576 4194304 9999");
    assert(mail.Status(std::string(32,'d')).empty() && mail.Poll(result)==0);
    auto prefix=nonce+"|"+token+"|";
    assert(mail.Answer(prefix+"WAIT") && !mail.Answer(prefix+"OK"));
    assert(!mail.Answer(std::string(32,'e')+"|"+token+"|"+hash+"|"+hash));
    assert(!mail.Answer(nonce+"|"+std::string(16,'d')+"|"+hash+"|"+hash));
    assert(mail.Answer(prefix+hash+"|"+hash) && mail.Poll(result)==1 && result.whole[31]==0xbb);
    assert(!mail.Answer(prefix+std::string(64,'a')+"|"+hash));
    mail.End();assert(!mail.Answer(prefix+hash+"|"+hash));
    assert(mail.Begin(nonce,token,7,1048576,4194304,9999) && mail.Answer(prefix+"CANCEL") && mail.Poll(result)<0);
    mail.End();
    std::cout<<"Paired SMB and NFS explorer: profile scope, browsing, review, current game parts, errors, drive changes and expired sessions passed.\n";
}
}
int main(){sphaira::devoptab::Test();}
