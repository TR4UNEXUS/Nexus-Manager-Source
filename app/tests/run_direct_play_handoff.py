"""Exercise the Switch handoff against a Windows writer fixture and a mock console."""
from pathlib import Path
import shutil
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
#include <openssl/sha.h>
#include <set>
#include <sstream>
namespace fs=std::filesystem;
inline void sha256CalculateHash(void* out,const void* input,size_t n){SHA256(static_cast<const unsigned char*>(input),n,static_cast<unsigned char*>(out));}
template <class F> struct Final {F f;~Final(){f();}};
#define ON_SCOPE_EXIT(action) Final on_exit{[&](){action;}}
#define R_FAILED(rc) ((rc)!=0)
#define R_SUCCEEDED(rc) ((rc)==0)
inline Result ncmInitialize(){return 0;}
inline void ncmExit(){}
namespace sphaira::fs {
struct Sd {Result CreateDirectoryRecursively(const std::string& s){std::filesystem::create_directories("sdmc:"+s);return 0;}};
inline Sd FsNativeSd(){return {};}
}
inline fs::path volume;
inline unsigned writes{},linked{}, system_id=1;
inline bool fail_link{};
inline const char* operator""_nx(const char* s,size_t){return s;}
namespace sphaira::ui { struct ProgressBox {Result ShouldExitResult(){return 0;}}; }
namespace nexus {
constexpr Result Invalid=99,Unavailable=100;
struct Entry {char name[256]{};u64 size{};bool directory{};};
struct Info {u64 size{};bool directory{};};
inline Result CheckUsbFirmware(){return 0;}
struct Status{u64 generation=7;bool Available(){return true;}};
struct Client {
    Result CreateDirectory(u64,const std::string& p){return fs::create_directory(Resolve(p))?0:77;}
    Result CreateFile(u64,const std::string& p,u64 size){std::ofstream f(Resolve(p),std::ios::binary);f.close();fs::resize_file(Resolve(p),size);return 0;}
    Result Write(u64,const std::string& p,u64 offset,const void* bytes,size_t len){std::fstream f(Resolve(p),std::ios::in|std::ios::out|std::ios::binary);f.seekp(offset);f.write(static_cast<const char*>(bytes),len);++writes;return f?0:88;}
    Result Flush(u64){return 0;}
    Result RenameNew(u64,const std::string& a,const std::string& b){if(fs::exists(Resolve(b)))return 88;fs::rename(Resolve(a),Resolve(b));return 0;}
    Result Query(Status& st){st={};return 0;}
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
inline bool missing_ticket{}, registered{};
enum class UsbImportStatus{Ready,Incomplete,TicketMissing};
struct Meta{u64 application_id{};};
struct Row{Meta record;UsbImportStatus status;std::string name, meta_path;};
struct UsbImportScan{std::vector<Row> titles;bool complete{};std::string detail;u64 generation{7};unsigned unreadable_ncas{},ignored_meta{};};
struct UsbImportResult{size_t imported{},skipped{};std::string detail,report_path;bool restart{};};
inline Result ScanUsbImports(ui::ProgressBox*,UsbImportScan& scan,u64 gen){
    if(gen!=7)return 71;
    scan.complete=true;
    scan.titles.push_back({{0x0100000000056000},UsbImportStatus::Ready,"Unrelated game"});
    if(missing_ticket)scan.titles.push_back({{0x0100000000023000},UsbImportStatus::TicketMissing,"Edited game"});
    return 0;
}
inline const char* UsbImportStatusText(UsbImportStatus status){return status==UsbImportStatus::TicketMissing?"Ticket missing":"Unknown";}
inline Result ImportUsbLibrary(ui::ProgressBox*,const UsbImportScan& scan,UsbImportResult& r,bool quick){
    if(!quick || scan.titles.size()!=1 || scan.titles[0].status!=UsbImportStatus::TicketMissing)return 72;
    r.skipped=1;return 0;
}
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
    for file in ("defines.hpp","nexus/manager.hpp", "nexus/usb_import.hpp", "nexus/routing_backup.hpp",
                 "nexus/usb_import_scan.hpp","nexus/localize.hpp", "nexus/nx_Client.hpp", "ui/progress_box.hpp"):
        (inc / file).write_text('#include "shim.hpp"\n')
    # Exercise the production reader/import controller, leaving the graphical dialog on the Switch.
    source=(app/"sphaira/source/nexus/shared_library.cpp").read_text()
    controller=source.split("namespace sphaira::nexusapp {",1)[1].split("void DisplaySharedUsbLibrary()",1)[0]
    (inc/"controller.hpp").write_text('#include "nexus/shared_library_format.hpp"\nnamespace sphaira::nexusapp {'+controller+'}\n')
    main = root / "test.cpp"
    main.write_text(r'''
#include "shim.hpp"
#include "nexus/pc_direct_play.hpp"
#include "nexus/direct_play_request.hpp"
#include <cassert>
#include "nexus/automatic_library.hpp"
#include "controller.hpp"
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
    Index index;assert(!ReadIndex(index) && index.games.size()==2 && index.games[item.family].usb);
    assert(index.games[item.family].name=="Edited game™");
    assert(!index.games.at(0x0100000000034000).usb);
    for(int i=0;i<2;++i){
        assert(!ImportIndex(&progress,index));
        assert(index.report.find("Direct Play games linked: 1")!=std::string::npos);
        assert(index.report.find("Games without a usable USB link: 0")!=std::string::npos);
        assert(index.report.find("SD, internal or unlocated games listed only: 1")!=std::string::npos);
    }
    missing_ticket=true;
    // A title without a portable Direct Play receipt has only its registered-content rights check.
    auto parked=path;parked+=".temp";
    std::filesystem::rename(path,parked);
    auto rc=ImportIndex(&progress,index);
    std::filesystem::rename(parked,path);
    assert(!rc && index.report.find("Ticket missing")!=std::string::npos);
    assert(index.report.find("Direct Play games linked: 0")!=std::string::npos);
    fs::remove_all(volume/"NexusLibrary"); fs::remove(volume/"Nexus-library.nxi");
    UsbImportScan scan; scan.complete=true;std::atomic_bool cancel{};
    scan.titles.push_back({{item.family},UsbImportStatus::Ready,"Test title","/registered/test.cnmt.nca"});
    assert(nexus::directplay::Parse(body,family,request));
    assert(!RememberLinkedSource(item.family,request.files.front().path));
    std::map<u64,std::string> names{{item.family,"Test title"}};
    assert(!SaveAutomaticLibrary(scan,cancel,names) && writes==1);
    assert(!SaveAutomaticLibrary(scan,cancel,names) && writes==1);
    scan.titles.push_back({{0x0100000000034000},UsbImportStatus::Ready,"Other game","/registered/other.cnmt.nca"});
    cancel=true;assert(SaveAutomaticLibrary(scan,cancel,names) && writes==1);cancel=false;
    assert(!SaveAutomaticLibrary(scan,cancel,names) && writes==2);
    Index automatic;assert(!ReadIndex(automatic) && automatic.games.size()==2);
    assert(automatic.games.at(item.family).paths.contains(request.files.front().path));
    assert(automatic.games.at(item.family).name=="Test title");
    fs::remove(volume/request.files.front().path.substr(1));
    Index removed;assert(!ReadIndex(removed) && removed.games.at(item.family).paths.empty());
    for(auto& e:fs::directory_iterator(volume/"NexusLibrary/automatic")){std::ofstream(e.path(),std::ios::app)<<"bad";break;}
    Index damaged;assert(!ReadIndex(damaged) && damaged.damaged==1 && damaged.games.size()==1);
    return 0;
}
''')
    test = root / "test"
    subprocess.run(["g++","-std=c++20","-O2","-I",str(inc),"-I",str(app/"sphaira/include"),
                    str(app/"sphaira/source/nexus/pc_direct_play.cpp"),str(app/"sphaira/source/nexus/automatic_library.cpp"),str(main),"-lcrypto","-o",str(test)],check=True)
    # The failure and retry tests change receipt filenames. Isolate them from the supplied fixture.
    scratch=root/"usb";scratch.mkdir()
    for folder in ("Games","NexusLibrary","nexus/pc-import/v1/direct-play"):
        shutil.copytree(drive/folder,scratch/folder)
    subprocess.run([str(test),str(scratch)],cwd=root,check=True)
    print("PC to Switch handoff passed for an edited NSP, failed import, retry, repeat import, per-console receipts, portable library index, restricted registration and missing-ticket reporting.")
