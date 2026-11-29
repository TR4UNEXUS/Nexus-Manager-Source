"""Exercise the Switch handoff against a Windows writer fixture and a mock console."""
from pathlib import Path
import subprocess
import sys
import tempfile

app = Path(__file__).resolve().parents[1]
drive = Path(sys.argv[1]).resolve(strict=True)
with tempfile.TemporaryDirectory() as temp:
    root = Path(temp)
    inc = root / "include"
    (inc / "nexus").mkdir(parents=True)
    (inc / "ui").mkdir()
    (inc / "switch.h").write_text(r'''
#pragma once
#include <cstdint>
using Result=unsigned;using u8=uint8_t;using u64=uint64_t;
#define MAKERESULT(m,d) (m+512*d)
#define R_TRY(exp) do { auto result=(exp);if(result)return result; } while(false)
#define R_UNLESS(test,err) do {if(!(test))return err;}while(false)
''')
    shim = r'''
#pragma once
#include "switch.h"
#include <algorithm>
#include <array>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>
namespace fs=std::filesystem;
inline fs::path volume;
inline unsigned linked{}, system_id=1;
inline bool fail_link{};
inline const char* operator""_nx(const char* s,size_t){return s;}
namespace sphaira::ui { struct ProgressBox {Result ShouldExitResult(){return 0;}}; }
namespace nexus {
constexpr Result Invalid=99,Unavailable=100;
struct Entry {char name[256]{};u64 size{};bool directory{};};
struct Info {u64 size{};bool directory{};};
struct Client {
    Result Check(u64 generation){return generation==7 ? 0 : Unavailable;}
    fs::path Resolve(const std::string& p) {return volume/p.substr(1);}
    Result List(u64,const std::string& dir,std::vector<Entry>& result) {
        if(!fs::exists(Resolve(dir)))return MAKERESULT(2,1);
        for(auto& f:fs::directory_iterator(Resolve(dir))){
            Entry e{};auto n=f.path().filename().string();std::strncpy(e.name,n.c_str(),255);
            e.directory=f.is_directory();e.size=e.directory ? 0 : f.file_size();result.push_back(e);
        } return 0;
    }
    Result Stat(u64,const std::string& p,Info& info) {
        if(!fs::exists(Resolve(p)))return MAKERESULT(2,1);
        info.directory=fs::is_directory(Resolve(p));info.size=info.directory?0:fs::file_size(Resolve(p));return 0;
    }
    Result Read(u64,const std::string& p,u64 off,void* out,size_t count,u64& got){
        std::ifstream in(Resolve(p),std::ios::binary);if(!in)return MAKERESULT(2,1);
        in.seekg(off);in.read(static_cast<char*>(out),count);got=in.gcount();return 0;
    }
};
}
namespace sphaira::nexusapp {
inline Result UsbImportSystemIdentity(std::array<u8,32>& key){key.fill(system_id);return 0;}
inline Result UsbImportPending(bool& pending){pending=false;return 0;}
inline Result MissingRoutingWithConsoleBackup(bool& missing){missing=false;return 0;}
inline Result LinkUsbPackages(ui::ProgressBox*,u64 gen,const std::vector<std::string>& paths,std::string&,u64 family,bool quick){
    if(gen!=7 || !quick || !family || paths.empty())return 76;
    for(auto& p:paths){std::ifstream in(volume/p.substr(1),std::ios::binary);char tag[4];in.read(tag,4);
        if(!in || memcmp(tag,"PFS0",4))return 77;}
    if(fail_link)return 78;
    ++linked;return 0;
}
}
'''
    (inc / "shim.hpp").write_text(shim)
    for file in ("nexus/manager.hpp", "nexus/usb_import.hpp", "nexus/routing_backup.hpp",
                 "nexus/localize.hpp", "nexus/nx_Client.hpp", "ui/progress_box.hpp"):
        (inc / file).write_text('#include "shim.hpp"\n')
    main = root / "test.cpp"
    main.write_text(r'''
#include "shim.hpp"
#include "nexus/pc_direct_play.hpp"
#include "nexus/direct_play_request.hpp"
#include <cassert>
int main(int argc,char** argv) {
    using namespace sphaira::nexusapp;
    volume=argv[1];fs::create_directory("sdmc:");
    std::vector<PcDirectPlay> items;
    std::string detail;sphaira::ui::ProgressBox progress;
    assert(!ListPcDirectPlay(7,items) && items.size()==1);
    auto item=items.front();assert(item.family==0x0100000000023000);
    auto path=volume/"nexus/pc-import/v1/direct-play"/item.name;
    std::ifstream input(path,std::ios::binary);
    std::string body((std::istreambuf_iterator<char>(input)),{});
    auto family=item.name.substr(0,16);
    nexus::directplay::Request request;
    assert(nexus::directplay::Parse(body,family,request));
    auto record=body.substr(0,body.find('\n',56)+1);
    for(auto bad:{"/Games/Else/test.nsp","/Games/Edited base/../bad.nsp","/Games/.cache/test.nsp"})
        assert(!nexus::directplay::Parse(record+"32\t"+bad+"\n",family,request));
    assert(!nexus::directplay::Parse(body.substr(0,body.size()-1),family,request));
    auto size_at=record.size();
    auto malformed=body;malformed[size_at]='-';
    assert(!nexus::directplay::Parse(malformed,family,request));
    auto old=item;old.revision.assign(32,'e');
    assert(ImportPcDirectPlay(&progress,old,detail) && !linked);
    fail_link=true;assert(ImportPcDirectPlay(&progress,item,detail)==78 && !linked);
    assert(!ListPcDirectPlay(7,items) && items.size()==1);
    fail_link=false;assert(!ImportPcDirectPlay(&progress,item,detail) && linked==1);
    assert(!ListPcDirectPlay(7,items) && items.empty());
    ++system_id;assert(!ListPcDirectPlay(7,items) && items.size()==1);
    return 0;
}
''')
    test = root / "test"
    subprocess.run(["g++","-std=c++20","-O2","-I",str(inc),"-I",str(app/"sphaira/include"),
                    str(app/"sphaira/source/nexus/pc_direct_play.cpp"),str(main),"-o",str(test)],check=True)
    subprocess.run([str(test),str(drive)],cwd=root,check=True)
    print("PC to Switch handoff passed for an edited NSP, failed import, retry, second launch and separate system.")
