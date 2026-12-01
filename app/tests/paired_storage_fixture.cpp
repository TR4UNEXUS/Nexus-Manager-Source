// Host tests for the paired storage commands. The two mount points live inside
// a temporary directory created by the runner. Only device-specific IO is stubbed.
#include "nexus/file_manager_core.hpp"
#include "nexus/wifi_link.hpp"
#include "nexus/game_order.hpp"
#include <cassert>
#include <charconv>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <openssl/sha.h>
namespace disk=std::filesystem;
using u64=uint64_t;using u8=uint8_t;using Result=uint32_t;
#define MAKERESULT(m,d) ((d)*512+(m))
#define R_TRY(v) do{Result rc_=(v);if(rc_)return rc_;}while(false)
#define R_UNLESS(c,r) do{if(!(c))return r;}while(false)
#define R_FAILED(r) ((r)!=0)
#define R_SUCCEEDED(r) ((r)==0)
template<class F> struct Finally{F fn;~Finally(){fn();}};
#define ON_SCOPE_EXIT(body) Finally cleanup_scope{[&](){body;}}
using FsDirEntryType=int;
struct Sha256Context{std::vector<u8> data;};
void sha256ContextCreate(Sha256Context* c){c->data.clear();}
void sha256ContextUpdate(Sha256Context* c,const void* ptr,size_t n){auto p=(const u8*)ptr;c->data.insert(c->data.end(),p,p+n);}
void sha256ContextGetHash(Sha256Context* c,u8* out){SHA256(c->data.data(),c->data.size(),out);}
static u64 generation[2]={101,202};
static disk::path native(bool usb,const std::string& path){
    assert(nexus::files::Canonical(path));return disk::path(usb?"usb":"sd")/path.substr(1);
}
namespace nexus{
constexpr Result Invalid=5,Unavailable=6;
namespace lifecycle{bool CanPoll(){return true;}}
struct Status{bool Available()const{return true;}};
struct Client{Result Query(Status&){return 0;}Result Check(u64 gen){return gen==generation[1]?0:Unavailable;}};
namespace mods{bool Title(const std::string& id){return id=="0100123400001000";}}
}
namespace sphaira::ui {struct ProgressBox{Result ShouldExitResult(){return 0;}};}
namespace sphaira::fs {struct FsNativeSd{
    Result GetFsOpenResult(){return 0;}
    Result GetEntryType(const char* p,FsDirEntryType*){return disk::exists(native(false,p))?0:MAKERESULT(2,1);}
};}
namespace sphaira::nexusapp{
struct Item{std::string name,path;u64 size{};bool directory{};};
Result ListFiles(bool usb,const std::string& path,std::vector<Item>& out,u64& gen){
    if(usb&&gen&&gen!=generation[1])return nexus::Unavailable;
    gen=generation[usb];out.clear();
    if(!disk::exists(native(usb,path)))return MAKERESULT(2,1);
    for(auto& e:disk::directory_iterator(native(usb,path))){
        auto name=e.path().filename().string();bool dir=e.is_directory();
        out.push_back({name,nexus::files::Child(path,name),dir?0:e.file_size(),dir});
    }return 0;
}}
namespace sphaira::nexusfiles{
using namespace nexus::files;
Result VolumeGeneration(ui::ProgressBox*,bool usb,u64& gen){gen=generation[usb];return 0;}
#include "file_structs.inc"
struct IO{
    using Result=::Result;static constexpr Result Invalid=5,Conflict=1026;
    struct Hash{Sha256Context s;void Update(const void* p,size_t n){sha256ContextUpdate(&s,p,n);}
        Digest Final(){Digest out{};sha256ContextGetHash(&s,out.data());return out;}};
    bool src,dst,use_dst;u64 a,b;std::string dest;
    IO(ui::ProgressBox*,bool source,u64 from,bool target=false,u64 to=0,bool used=false,std::string root={},std::string final={})
      :src(source),dst(target),use_dst(used),a(from),b(to),dest(std::move(final)){}
    Result Open(){return Check();}
    Result Check(){return a==generation[src]&&(!use_dst||b==generation[dst])?0:Invalid;}
    void Progress(const char*,const std::string&,u64,u64){} void EndRead(){}
    size_t BufferSize(){return 8;}
    Result List(bool u,const std::string& path,std::vector<std::string>& out){
        std::vector<nexusapp::Item> items;u64 gen=generation[u];R_TRY(nexusapp::ListFiles(u,path,items,gen));
        out.clear();for(auto& i:items)out.push_back(i.name);return 0;
    }
    Result Stat(bool u,const std::string& path,Entry& e,bool& exists){auto p=native(u,path);
        exists=disk::exists(p);if(exists)e={path,disk::is_directory(p)?0:disk::file_size(p),disk::is_directory(p)};return Check();}
    Result Preflight(u64){return Check();}
    Result Create(bool u,const std::string& path,u64 n){auto p=native(u,path);if(disk::exists(p))return Conflict;
        std::ofstream(p,std::ios::binary).close();disk::resize_file(p,n);return 0;}
    Result Directory(bool u,const std::string& path){return disk::create_directory(native(u,path))?0:Conflict;}
    Result NewStage(bool dir,u64 n,std::string& stage){stage=Child(Parent(dest),".nexus-fm-"+std::string(32,'1'));
        return dir?Directory(dst,stage):Create(dst,stage,n);}
    Result Read(bool u,const std::string& path,u64 off,void* data,size_t n,u64& actual){std::ifstream f(native(u,path),std::ios::binary);
        f.seekg(off);f.read((char*)data,n);actual=f.gcount();return 0;}
    Result Write(bool u,const std::string& path,u64 off,const void* data,size_t n){std::fstream f(native(u,path),std::ios::out|std::ios::in|std::ios::binary);
        f.seekp(off);f.write((const char*)data,n);return f?0:Invalid;}
    Result Remove(bool u,const std::string& path,u64,bool){return disk::remove(native(u,path))?0:Invalid;}
    Result Flush(bool){return Check();}
    Result Publish(const std::string& from,const std::string& to,bool){if(disk::exists(native(dst,to)))return Conflict;disk::rename(native(dst,from),native(dst,to));return 0;}
};
std::string TransferPreview(const Plan&){return {};}std::string DeletePreview(const DeletePlan&){return {};}
void Failure(Report&,bool,bool,const std::string&){}std::string Location(bool,const std::string& p){return p;}
#include "file_ops.inc"
#include "browser.inc"
}
#include "mod_types.inc"
#include "mod_ops.inc"
static void InstalledGameView(){
    using namespace nexus::game_order;
    struct Game{u64 id;std::string name;std::array<bool,3> size_known;std::array<u64,3> installed_bytes;bool location_checked{};std::array<u64,3> bytes{};};
    std::vector<Game> titles{{10,"alpha",{true,false,true},{5,0,25}},{20,"Bravo",{true,false,false},{15,0,0}},
        {30,"Delta",{},{0,0,0}},{40,"café",{false,true,false},{0,10,0}}};
    auto ordered=[&](Storage storage,Sort sort){auto rows=Arrange(titles,storage,sort);
        std::string ids;for(const auto& game:rows)ids+=std::to_string(game.id)+" ";return ids;};
    assert(ordered(Storage::All,Sort::Name)=="10 20 40 30 ");
    assert(ordered(Storage::All,Sort::Largest)=="10 20 40 30 ");
    assert(ordered(Storage::All,Sort::Smallest)=="40 20 10 30 ");
    assert(ordered(Storage::Sd,Sort::Largest)=="20 10 ");
    assert(ordered(Storage::Usb,Sort::Name)=="10 ");
    assert(ordered(Storage::Unknown,Sort::Name)=="30 ");
    assert(ordered(Storage::All,Sort::Location)=="10 20 40 30 ");
}
int main(){
    InstalledGameView();
    using namespace sphaira;
    using namespace nexusfiles;
    for(bool usb:{false,true}){disk::create_directories(native(usb,"/out"));disk::create_directories(native(usb,"/atmosphere/contents"));}
    auto call=[&](std::string op,std::string path,std::string body="",size_t declared=0){
        size_t pos=0;std::string reply;
        bool ok=BrowserRequest(op,path,declared,[&](void* data,size_t n){auto count=std::min(n,body.size()-pos);std::memcpy(data,body.data()+pos,count);pos+=count;return int(count);},
            [&](const void* data,size_t n){reply.append((const char*)data,n);return true;});
        return ok?reply:std::string("ERR");
    };
    assert(call("BROWSESD","/").find("NXDIR1\t101\n")!=std::string::npos);
    assert(call("BROWSEUSB","/").find("NXDIR1\t202\n")!=std::string::npos);
    const std::string sha="ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";
    for(bool usb:{false,true}){
        std::string id=usb?"USB|202|":"SD|101|";
        assert(call("FILEDIR",id+"/dir")=="OK\n");
        assert(call("FILEDIR",id+"/dir")=="OK\n");
        assert(call("FILEPUT",id+sha+"|/dir/test","abc",3)=="READY\nOK\n");
        assert(call("FILEPUT",id+sha+"|/dir/test","def",3)=="EXISTS\n");
        assert(call("FILEPUT",id+sha+"|/dir/broken","a",3).starts_with("READY\nFAILED"));
        assert(call("FILEPUT",id+sha+"|/dir/bad-hash","def",3).starts_with("READY\nFAILED"));
        assert(std::distance(disk::directory_iterator(native(usb,"/dir")),disk::directory_iterator{})==1);
        assert(call("FILEPUT",id+sha+"|/atmosphere/usb_content/file","abc",3).starts_with("FAILED"));
    }
    std::string details;
    assert(!PasteFromPc(nullptr,"COPY|SD|101|F|3|/dir/test|USB|202|/out",details));
    assert(disk::exists(native(false,"/dir/test"))&&disk::file_size(native(true,"/out/test"))==3);
    assert(PasteFromPc(nullptr,"CUT|SD|101|F|3|/dir/test|USB|202|/out",details));
    assert(disk::exists(native(false,"/dir/test")));
    assert(!PasteFromPc(nullptr,"CUT|USB|202|D|0|/dir|SD|101|/out",details));
    assert(!disk::exists(native(true,"/dir"))&&disk::file_size(native(false,"/out/dir/test"))==3);
    assert(PasteFromPc(nullptr,"CUT|SD|212|F|3|/dir/test|USB|202|/",details));
    auto review=[&](const std::string& target){
        auto response=call("FILEREVIEW",target);
        auto at=response.find("NXDEL1\t");assert(at!=response.npos);
        return response.substr(at+7,64);
    };
    for(bool usb:{false,true}){
        const std::string medium=usb?"USB|202|":"SD|101|";
        auto dir=native(usb,"/delete-me");disk::create_directory(dir);
        std::ofstream(dir/"first.bin")<<"123";
        auto target=medium+"D|0|/delete-me";
        auto old=review(target);
        assert(disk::file_size(dir/"first.bin")==3);
        std::ofstream(dir/"new.bin")<<"456";
        assert(RemoveFromPc(nullptr,old+"|"+target,details));
        assert(disk::file_size(dir/"first.bin")==3 && disk::file_size(dir/"new.bin")==3);
        auto current=review(target);
        ++generation[usb];
        assert(RemoveFromPc(nullptr,current+"|"+target,details)&&disk::exists(dir));
        --generation[usb];
        assert(RemoveFromPc(nullptr,current+"|"+medium+"D|0|/out",details)&&disk::exists(dir));
        assert(!RemoveFromPc(nullptr,current+"|"+target,details)&&!disk::exists(dir));
        std::ofstream(native(usb,"/single.bin"))<<"abc";
        target=medium+"F|3|/single.bin";assert(!RemoveFromPc(nullptr,review(target)+"|"+target,details));
        assert(disk::exists(native(usb,"/out"))&&!disk::exists(native(usb,"/single.bin")));
        for(auto protected_path:{"/","/switch","/atmosphere","/atmosphere/usb_content","/registered","/bootloader","/atmosphere/package3","/payload.bin"})
            assert(call("FILEREVIEW",medium+"D|0|"+protected_path).find("NXDEL1")==std::string::npos);
    }
    const std::string title="0100123400001000",root="/atmosphere/contents/"+title;
    for(bool usb:{false,true}){disk::create_directories(native(usb,root+"/romfs/a"));std::ofstream(native(usb,root+"/romfs/a/mod"))<<"123";}
    disk::create_directories(native(false,root+"/cheats"));std::ofstream(native(false,root+"/cheats/test"))<<"12";
    disk::create_directories(native(true,"/atmosphere/contents/sysmodule/flags"));
    modcontents::Listing mods;assert(!modcontents::Scan(nullptr,202,mods)&&mods.rows.size()==4);
    auto find=[&](bool usb,std::string kind){return *std::find_if(mods.rows.begin(),mods.rows.end(),[&](auto& r){return r.usb==usb&&r.kind==kind;});};
    auto sdmod=find(false,"RomFS");assert(sdmod.bytes==3&&sdmod.review.size()==64);
    auto system=find(true,"Folder");assert(system.review.empty()&&modcontents::Remove(nullptr,system,details));
    std::ofstream(native(false,root+"/romfs/a/mod"))<<"1234";
    assert(modcontents::Remove(nullptr,sdmod,details)&&disk::exists(native(false,root+"/romfs/a/mod")));
    assert(!modcontents::Scan(nullptr,202,mods));sdmod=find(false,"RomFS");
    assert(!modcontents::Remove(nullptr,sdmod,details)&&!disk::exists(native(false,root+"/romfs")));
    assert(disk::exists(native(false,root+"/cheats/test"))&&disk::exists(native(true,root+"/romfs/a/mod")));
    std::cout<<"Paired browser upload, collisions, interrupted reads, hash failures, copy/move and physical mod inventory and deletion passed.\n";
}

