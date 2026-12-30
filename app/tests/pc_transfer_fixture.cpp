#include "nexus/transfer_policy.hpp"
#include "nexus/direct_upload_writer.hpp"
#include "nexus/nx_Policy.hpp"
#include "nexus/transfer_activity.hpp"
#include "nexus/paired_activity.hpp"
#include "nexus/ftp_stream.hpp"
#include "nexus/wifi_link.hpp"
#include "nexus/badge_format.hpp"
#include "nexus/paired_removal.hpp"
#include "nexus/direct_play_request.hpp"
#include "nexus/shared_library_format.hpp"
#include "nexus/file_manager_core.hpp"
#include "nexus/pc_scan.hpp"
#include <openssl/sha.h>
#include <optional>
#include <dirent.h>
#include <fstream>
template<class Fn> struct FinalAction {Fn fn;~FinalAction(){fn();}};
#define JOIN_(a,b) a##b
#define JOIN(a,b) JOIN_(a,b)
#define ON_SCOPE_EXIT(body) FinalAction JOIN(cleanup,__LINE__){[&](){body;}}
#include <future>
#include <algorithm>
#include <atomic>
#include <cassert>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <deque>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <sys/stat.h>
#include <vector>
#include <thread>
using u8=uint8_t;using u32=uint32_t;using u64=uint64_t;using s64=int64_t;using Result=u32;
struct Thread { std::thread native; void (*run)(void*){}; void* argument{}; };
bool fail_worker_start{};
Result threadCreate(Thread* t, void (*run)(void*), void* arg, void*, size_t, int, int) {
    t->run=run; t->argument=arg; return 0;
}
Result threadStart(Thread* t) {
    if (fail_worker_start) return 1;
    t->native=std::thread(t->run,t->argument);
    return 0;
}
void threadWaitForExit(Thread* t) { t->native.join(); }
void threadClose(Thread*) {}
struct Sha256Context {std::vector<u8> bytes;};
void sha256ContextCreate(Sha256Context* c){c->bytes.clear();}
void sha256ContextUpdate(Sha256Context* c,const void* p,size_t n){auto data=static_cast<const u8*>(p);c->bytes.insert(c->bytes.end(),data,data+n);}
void sha256ContextGetHash(Sha256Context* c,u8* out){SHA256(c->bytes.data(),c->bytes.size(),out);}
void randomGet(void* p,size_t n){std::memset(p,7,n);}
#define MAKERESULT(m,d) (u32((d)*512+(m)))
#define R_TRY(x) do{const Result rc_=(x);if(rc_)return rc_;}while(false)
#define R_UNLESS(c,r) do{if(!(c))return r;}while(false)
#define R_FAILED(r) ((r)!=0)
#define R_SUCCEEDED(r) ((r)==0)
constexpr int Module_Libnx=345,LibnxError_BadInput=4,FS_MAX_PATH=769;
constexpr int FsCreateOption_BigFile=1,FsOpenMode_Write=2,FsOpenMode_Append=4,FsOpenMode_Read=1,FsWriteOption_None=0,FsReadOption_None=0,FsDirOpenMode_ReadDirs=1,FsDirOpenMode_ReadFiles=2;
enum FsDirEntryType {FsDirEntryType_Dir,FsDirEntryType_File};
struct FsDirectoryEntry {char name[769]{};FsDirEntryType type{};s64 file_size{};};
struct FsFileSystem {};
struct FsFile {std::string path;bool live{};};
struct FsDir {std::vector<FsDirectoryEntry> entries;size_t pos{};bool live{};};
// The isolated transfer fixture has no NAS connection or savedata service.
namespace sphaira::devoptab {
bool PairedNetworkAvailable(){return true;}
bool PairedNetworkSdAvailable(){return false;}
std::string NetworkReport(std::string_view){return {};}
}
namespace sphaira::nexusmanager {
std::string SaveReceipt(std::string_view,unsigned){return {};}
}
namespace sphaira::modcontents {
struct Row {std::string review;};
struct Listing {std::vector<Row> rows;};
Result Scan(void*,u64,Listing& l){l.rows={{std::string(64,'a')}};return 0;}
std::string Encode(const Listing&){return "NXMOD1\n";}
}
namespace sphaira::nexusfiles {
bool BrowserRequest(std::string_view op,std::string_view path,u64,const nexus::wifi::Read&,const nexus::wifi::Send& send){
    return op=="BROWSESD"&&path=="/"&&send("SD\n",3);
}
}
namespace sphaira::nexusapp::exchange {
enum class CleanupKind{Game,Ticket};enum class Target{Sd,Internal,Usb};
struct CleanupItem{CleanupKind kind=CleanupKind::Game;Target target=Target::Sd;u64 application=1234,generation=0;std::string name{};};
struct MockPort{std::string name;bool usb{};};
struct Request{std::string filename;CleanupItem item;std::shared_ptr<const MockPort> nro{};};
std::map<std::string,std::shared_ptr<const MockPort>> offered_nros;
PairedRemoval<CleanupItem> paired_removal;
constexpr char Inbox[]=".";std::string session="abc";std::map<std::string,CleanupItem> offered{{"game",{}}};
std::mutex review_mutex;std::optional<Request> wifi_review;
bool IsModGame(u64 id){return id==0x0100123400000000ULL;}
// REVIEW_PRODUCTION
}
namespace fake {
constexpr Result MissingSd=MAKERESULT(2,1),MissingUsb=MAKERESULT(140,205),Io=99,Changed=98;
struct Disk {std::map<std::string,std::vector<u8>> files;std::set<std::string> dirs{"/","/switch","/switch/nexusmanager","/switch/nexusmanager/transfers","/switch/nexusmanager/transfers/install"};size_t reads{},writes{},renames{},flushes{},creates{};};
inline Disk sd,usb;inline u64 generation=42;inline bool fail_delete{},fail_write{},fail_rename{},fail_flush{},mounted=true,can_poll=true;
std::function<void()> first_usb_write;
inline int ncm_refs{},ncm_opens{},ncm_closes{};inline Result ncm_error{},firmware_error{},mutation_error{},query_error{};
inline std::map<std::string,Result> log;
Result Type(Disk& d,const std::string& p,FsDirEntryType* t,Result missing){if(d.dirs.contains(p)){*t=FsDirEntryType_Dir;return 0;}if(d.files.contains(p)){*t=FsDirEntryType_File;return 0;}return missing;}
Result Create(Disk& d,const std::string& p,s64 n,bool replace=false){if((d.files.contains(p)&&!replace)||d.dirs.contains(p))return Io;assert(n>=0&&n<8*1024*1024);d.files[p]=std::vector<u8>(n);++d.creates;return 0;}
Result Write(Disk& d,const std::string& p,s64 off,const void* b,u64 n){if(fail_write)return Io;if(&d==&usb && off==0 && first_usb_write)first_usb_write();auto it=d.files.find(p);if(it==d.files.end())return Io;assert(off>=0&&off+n<8*1024*1024);auto& v=it->second;v.resize(std::max<u64>(v.size(),off+n));memcpy(v.data()+off,b,n);++d.writes;return 0;}
Result Read(Disk& d,const std::string& p,s64 off,void* b,u64 n,u64* got){auto it=d.files.find(p);if(it==d.files.end())return Io;assert(off>=0&&u64(off)<=it->second.size());*got=std::min<u64>(n,it->second.size()-off);if(*got)memcpy(b,it->second.data()+off,*got);++d.reads;return 0;}
Result Rename(Disk& d,const std::string& a,const std::string& b){if(fail_rename||!d.files.contains(a)||d.files.contains(b))return Io;d.files[b]=std::move(d.files[a]);d.files.erase(a);++d.renames;return 0;}
std::vector<FsDirectoryEntry> Entries(Disk& d,const std::string& p){std::vector<FsDirectoryEntry> out;for(const auto& [name,data]:d.files)if(name.starts_with(p+"/")&&name.find('/',p.size()+1)==name.npos){FsDirectoryEntry e{};snprintf(e.name,sizeof(e.name),"%s",name.substr(p.size()+1).c_str());e.file_size=data.size();e.type=FsDirEntryType_File;out.push_back(e);}return out;}
}
Result fsFsGetEntryType(FsFileSystem*,const char* p,FsDirEntryType* t){return fake::Type(fake::sd,p,t,fake::MissingSd);}
Result fsFsGetTotalSpace(FsFileSystem*,const char*,s64* n){*n=1LL<<30;return 0;}
Result fsFsGetFreeSpace(FsFileSystem*,const char*,s64* n){*n=1LL<<29;return 0;}
Result fsFsCreateDirectory(FsFileSystem*,const char* p){fake::sd.dirs.insert(p);return 0;}
Result fsFsCreateFile(FsFileSystem*,const char* p,s64 n,int){return fake::Create(fake::sd,p,n);}
Result fsFsOpenFile(FsFileSystem*,const char* p,int,FsFile* f){if(!fake::sd.files.contains(p))return fake::MissingSd;*f={p,true};return 0;}
Result fsFileGetSize(FsFile* f,s64* n){assert(f->live);*n=fake::sd.files.at(f->path).size();return 0;}
Result fsFileWrite(FsFile* f,s64 o,const void* b,u64 n,int){assert(f->live);return fake::Write(fake::sd,f->path,o,b,n);}
Result fsFileRead(FsFile* f,s64 o,void* b,u64 n,int,u64* got){assert(f->live);return fake::Read(fake::sd,f->path,o,b,n,got);}
Result fsFileFlush(FsFile* f){assert(f->live);++fake::sd.flushes;return fake::fail_flush?fake::Io:0;}
void fsFileClose(FsFile* f){assert(f->live);f->live=false;}
Result fsFsCommit(FsFileSystem*){++fake::sd.flushes;return fake::fail_flush?fake::Io:0;}
Result fsFsDeleteFile(FsFileSystem*,const char* p){if(fake::fail_delete)return fake::Io;return fake::sd.files.erase(p)?0:fake::MissingSd;}
Result fsFsRenameFile(FsFileSystem*,const char* a,const char* b){return fake::Rename(fake::sd,a,b);}
Result fsFsOpenDirectory(FsFileSystem*,const char* p,int,FsDir* d){if(!fake::sd.dirs.contains(p))return fake::MissingSd;*d={fake::Entries(fake::sd,p),0,true};return 0;}
Result fsDirRead(FsDir* d,s64* n,size_t count,FsDirectoryEntry* e){assert(d->live&&count==1);*n=d->pos<d->entries.size();if(*n)*e=d->entries[d->pos++];return 0;}
void fsDirClose(FsDir* d){assert(d->live);d->live=false;}
Result ncmInitialize(){++fake::ncm_opens;if(fake::ncm_error)return fake::ncm_error;++fake::ncm_refs;return 0;}
void ncmExit(){assert(fake::ncm_refs>0);--fake::ncm_refs;++fake::ncm_closes;}
namespace nexus {
constexpr Result Unavailable=97;
namespace lifecycle {bool CanPoll(){return fake::can_poll;}}
void Log(const char* phase,Result r=0,u64=0){fake::log[phase]=r;}
Result CheckUsbFirmware(){assert(fake::ncm_refs>0);return fake::firmware_error;}
Result CheckUsbMutationAllowed(){assert(fake::ncm_refs>0);return fake::mutation_error;}
struct Status {u64 generation{};bool ready{};bool Available()const{return generation&&ready;}};
struct Space {u64 free{},total{};};struct Info {u64 size{};bool directory{};};struct Entry {char name[256]{};u64 size{};bool directory{};};
Result QueryDestination(Target target,Space& space){assert(target==Target::Internal && fake::ncm_refs>0);space={1ULL<<29,1ULL<<30};return 0;}
struct Client {
 Result Query(Status& s){s={fake::generation,fake::mounted};return fake::query_error;}
 Result Check(u64 g){return g&&fake::mounted&&g==fake::generation?0:fake::Changed;}
 Result Stat(u64 g,const std::string& p,Info& i){R_TRY(Check(g));FsDirEntryType type;R_TRY(fake::Type(fake::usb,p,&type,fake::MissingUsb));i={type==FsDirEntryType_File?fake::usb.files.at(p).size():0,type==FsDirEntryType_Dir};return 0;}
 Result GetSpace(u64 g,Space& s){R_TRY(Check(g));s={1ULL<<29,1ULL<<30};return 0;}
 Result CreateDirectory(u64 g,const std::string& p){R_TRY(Check(g));fake::usb.dirs.insert(p);return 0;}
 Result CreateFile(u64 g,const std::string& p,s64 n){R_TRY(Check(g));return fake::Create(fake::usb,p,n,true);}
 Result Write(u64 g,const std::string& p,s64 o,const void* b,u64 n){R_TRY(Check(g));return fake::Write(fake::usb,p,o,b,n);}
 Result Read(u64 g,const std::string& p,s64 o,void* b,u64 n,u64& got){R_TRY(Check(g));return fake::Read(fake::usb,p,o,b,n,&got);}
 Result DeleteInstallTemporary(u64 g,const std::string& p,u64 size){R_TRY(Check(g));if(fake::fail_delete)return fake::Io;Info info{};R_TRY(Stat(g,p,info));R_UNLESS(nexus::transfer::TemporaryInstallPath(p)&&!info.directory&&size&&info.size==size,fake::Io);fake::usb.files.erase(p);return 0;}
 Result DeleteFileManagerEntry(u64 g,const std::string& p,u64 size,bool directory,const std::string& root){R_TRY(Check(g));Info i{};R_TRY(Stat(g,p,i));R_UNLESS(!directory&&!i.directory&&i.size==size&&p==root&&files::StagePath(p),fake::Io);fake::usb.files.erase(p);return 0;}
 Result RenameNew(u64 g,const std::string& a,const std::string& b){R_TRY(Check(g));return fake::Rename(fake::usb,a,b);}
 Result Flush(u64 g){R_TRY(Check(g));++fake::usb.flushes;return fake::fail_flush?fake::Io:0;}
 Result List(u64 g,const std::string& p,std::vector<Entry>& out){R_TRY(Check(g));for(const auto& e:fake::Entries(fake::usb,p)){Entry item;snprintf(item.name,sizeof(item.name),"%s",e.name);item.size=e.file_size;item.directory=e.type==FsDirEntryType_Dir;out.push_back(item);}return 0;}
};
Result AwaitUsbDestination(Client& c,u64 expected,Status& s){
    R_TRY(c.Query(s));
    return s.Available()&&(!expected||s.generation==expected)?0:Unavailable;
}
namespace pairedcleanup { bool Request(std::string_view,std::string_view,u64,const wifi::Read&,const wifi::Send&){return false;} }
namespace directupload {
// PRODUCTION_LINK
// DIRECT_UPLOAD_PRODUCTION
}
namespace transfer {
enum class Mode {Off,Cable,Ftp,PairedWifi};
struct InstallJob {bool usb{};u64 generation{},size{};std::string path;std::shared_ptr<FtpStream> stream;u64 upload_id{};std::string display_name{};std::vector<u8> icon{};Target destination{Target::Sd};};
// AREA_PRODUCTION
std::vector<std::shared_ptr<Area>> areas;
enum FtpVfsOpenMode {FtpVfsOpenMode_READ,FtpVfsOpenMode_WRITE,FtpVfsOpenMode_APPEND};
// BRIDGE_PRODUCTION
// INSTALL_QUEUE_PRODUCTION
u64 ProbeUsb(){
// USB_PREFLIGHT_PRODUCTION
return usbPin;
}
}
}
using namespace nexus::transfer;
static void Reset(){fake::sd={};fake::usb={};fake::generation=42;fake::mounted=fake::can_poll=true;fake::fail_write=fake::fail_flush=fake::fail_rename=false;fake::ncm_refs=fake::ncm_opens=fake::ncm_closes=0;fake::ncm_error=fake::firmware_error=fake::mutation_error=fake::query_error=0;fake::log.clear();jobs.clear();activeUpload={};fake::fail_delete=false;ftpStream.reset();areas.clear();installBusy=installFailed=false;received=sent=completed=0;fsOpen=true;usbProblem.clear();mode=Mode::Ftp;activity::Get().Start("Test session");}
static std::string FtpPath(Use use,const std::string& leaf={}){return "/"+std::string(VolumeName(use))+":/"+leaf;}
// Explicit staged-owner adapter for cable/staging regression tests.
int staged_open(void* user,const char* p,FtpVfsOpenMode m){
 auto& f=*static_cast<File**>(user);f=nullptr;std::string name;auto* a=Route(p,name,m!=FtpVfsOpenMode_READ);
 if(!a||m==FtpVfsOpenMode_APPEND)return -1;
 return ftp_result(m==FtpVfsOpenMode_WRITE?a->ReceiveFtp(name,&f):a->Open(name,false,-1,&f));
}
void StreamingTests(){
 using namespace std::chrono_literals;
 for(auto use:{Use::InstallSd,Use::InstallUsb})for(const auto* extension:{"nsp","NSZ","xci","XCZ"}){
  Reset();areas.push_back(std::make_shared<Area>(use,use==Use::InstallUsb?42:0));
  const auto path=FtpPath(use,std::string("Streaming.")+extension);
  auto& disk=use==Use::InstallUsb?fake::usb:fake::sd;
  const auto old=std::string(Base(use))+"/Streaming."+extension;
  disk.files[old]={'o','l','d'};disk.files[old+".partial"]={'k'};
  const auto saved=disk.files;
  struct stat stat{};assert(bridge_stat(path.c_str(),&stat)<0&&errno==ENOENT);
  Dir* listing{};assert(!bridge_opendir(&listing,FtpPath(use).c_str()));
  assert(std::string(bridge_readdir(&listing,nullptr))==InstallGuideName&&!bridge_readdir(&listing,nullptr));assert(!bridge_closedir(&listing));
  File* f{};assert(!bridge_open(&f,path.c_str(),FtpVfsOpenMode_WRITE));assert(f->stream&&jobs.size()==1);
  File* conflict{};assert(bridge_open(&conflict,path.c_str(),FtpVfsOpenMode_WRITE)<0&&!conflict);
  InstallJob job;assert(TakeInstall(job));assert(job.stream&&job.usb==(use==Use::InstallUsb)&&job.generation==(job.usb?42:0));
  // Consumer starts before EOF. Real FTP VFS writes feed the same bounded
  // pipe for both immutable targets; neither filesystem receives a package.
  std::promise<void> first;std::atomic_bool eof{},allow_commit{};
  std::vector<u8> payload(9*1024*1024+17);for(size_t i=0;i<payload.size();++i)payload[i]=i%251;
  std::vector<u8> installed_bytes;
  auto consumer=std::async(std::launch::async,[&]{
   std::vector<u8> block(73129);u64 got{};bool started{};
   for(;;){assert(!job.stream->Read(block.data(),block.size(),got,[]{return Result(0);}));if(!got)break;
    installed_bytes.insert(installed_bytes.end(),block.begin(),block.begin()+got);
    if(!started){assert(!eof);first.set_value();started=true;}
   }
   while(!allow_commit)std::this_thread::yield();job.stream->Complete(0);
  });
  assert(bridge_write(&f,payload.data(),1024)==1024);first.get_future().wait();
  assert(bridge_write(&f,payload.data()+1024,payload.size()-1024)==int(payload.size()-1024));
  eof=true;auto finish=std::async(std::launch::async,[&]{return bridge_finish(&f);});
  assert(finish.wait_for(30ms)==std::future_status::timeout); // no premature FTP success
  allow_commit=true;assert(finish.get()==0);consumer.get();FinishInstall(0);
  assert(installed_bytes==payload&&disk.files==saved&&fake::sd.creates==0&&fake::usb.creates==0);
  assert(!ftpStream&&!installBusy&&activity::Get().Read().installed==1);
  // The next package can start before the old UI completion callback runs.
  installBusy=true;File* next{};assert(!bridge_open(&next,path.c_str(),FtpVfsOpenMode_WRITE));
  assert(bridge_close(&next)<0);assert(installFailed);installBusy=false;
 }
 // An aborted upload unblocks a waiting consumer and cannot be successful.
 Reset();areas.push_back(std::make_shared<Area>(Use::InstallUsb,42));File* f{};
 assert(!bridge_open(&f,FtpPath(Use::InstallUsb,"Abort.nsp").c_str(),FtpVfsOpenMode_WRITE));
 InstallJob job;assert(TakeInstall(job));auto read=std::async(std::launch::async,[&]{u8 byte;u64 n;return job.stream->Read(&byte,1,n,[]{return Result(0);});});
 assert(bridge_close(&f)<0&&read.get()!=0);job.stream->Complete(99);FinishInstall(99);
 assert(fake::sd.files.empty()&&fake::usb.files.empty()&&!activity::Get().Read().installed);
 // Destination unavailable at open never creates a stream or falls back to SD.
 Reset();areas.push_back(std::make_shared<Area>(Use::InstallUsb,42));fake::mounted=false;
 assert(bridge_open(&f,FtpPath(Use::InstallUsb,"Missing.nsp").c_str(),FtpVfsOpenMode_WRITE)<0&&!f&&jobs.empty());
 // Stop/worker failure wakes a producer blocked by backpressure.
 FtpStream small(32);std::vector<u8> large(128,7);
 auto writer=std::async(std::launch::async,[&]{return small.Write(large.data(),0,large.size());});
 while(small.Received()!=32)std::this_thread::yield();small.Cancel(1234);assert(writer.get()==1234);
 FtpStream incomplete;assert(!incomplete.Write("abc",0,3));incomplete.Complete(0);assert(incomplete.WaitResult()!=0);
 std::cout<<"Actual FTP bridge: SD/USB live streaming before EOF, all formats, no staged package, backpressure, sequential uploads, aborts, commit acknowledgement and target isolation passed\n";
}
void CleanupTests(){
 for(auto use:{Use::InstallSd,Use::InstallUsb})for(int test=0;test<9;++test){
  Reset();areas.push_back(std::make_shared<Area>(use,use==Use::InstallUsb?42:0));
  auto& disk=use==Use::InstallUsb?fake::usb:fake::sd;auto& other=use==Use::InstallUsb?fake::sd:fake::usb;
  const auto base=std::string(Base(use));disk.files[base+"/Old.nsp"]={'o'};disk.files[base+"/Other.partial"]={'p'};
  File* file{};assert(staged_open(&file,FtpPath(use,"New.nsp").c_str(),FtpVfsOpenMode_WRITE)==0);
  assert(bridge_write(&file,"content",7)==7&&bridge_finish(&file)==0);
  InstallJob job;assert(TakeInstall(job)&&job.upload_id&&job.size==7);
  const auto path=job.path;other.files[path]={'x'};const auto other_before=other.files;
  if(test==1)job.upload_id=0;
  if(test==2)job.path=base+"/Old.nsp";
  if(test==3)job.size=8;
  if(test==4)fake::fail_delete=true;
  if(test==5)fake::can_poll=false;
  if(test==6)activeUpload={}; // Stop invalidates ownership before closing storage.
  if(test==7){if(job.usb)++fake::generation;else fsOpen=false;}
  if(test==8)disk.files[path].push_back('!');
  const auto rc=RemoveInstalledUpload(job);
  assert((rc==0)==(test==0));assert(disk.files.contains(path)==(test!=0));
  assert(disk.files.at(base+"/Old.nsp")==std::vector<u8>{'o'});
  assert(disk.files.at(base+"/Other.partial")==std::vector<u8>{'p'}&&other.files==other_before);
  if(!test){disk.files[path]={'r','e','p','l','a','c','e'};assert(RemoveInstalledUpload(job));assert(disk.files.contains(path));}
  FinishInstall(0);
 }
 for(unsigned rc:{0u,1u,99u})for(size_t installed:{0,1,4})for(size_t skipped:{0,1,3})
  assert(InstalledEntirePackage(rc,installed,skipped)==(!rc&&installed>0&&!skipped));
 for(const auto* p:{"sdmc:/switch/nexusmanager/transfers/install/a.nsp","SDMC:/SWITCH/NEXUSMANAGER/TRANSFERS/INSTALL/a.NSP","sdmc:/switch","sdmc:/switch/nexusmanager/transfers","sdmc:/switch/nexusm~1/transfers/install/a.nsp","sdmc:/switch/nexusmanager./transfers/install/a.nsp","sdmc:/games/../switch/nexusmanager/transfers/install/a.nsp"})assert(!SdMutationAllowed(p));
 for(const auto* p:{"sdmc:/games/a.nsp","sdmc:/games/a.partial","sdmc:/switch/Other/app.nro","sdmc:/switch/nexusmanager/transfers/ordinary.nsp"})assert(SdMutationAllowed(p));
 for(const auto* p:{"/games/a.nsp","/switch/nexusmanager/transfers/install","/switch/nexusmanager/transfers/install/a.partial","/switch/nexusmanager/transfers/install/a/../a.nsp"})assert(!TemporaryInstallPath(p));
 std::cout<<"Successful staged cleanup, ownership, stale media, failures, unrelated files and raw FTP staging guards passed\n";
}
static void LargePairedInstall(){
    Reset();mode=Mode::PairedWifi;fake::mounted=true;
    areas.push_back(std::make_shared<Area>(Use::InstallUsb,42));
    const size_t length=32*1024*1024+17;
    std::vector<u8> pkg(length);
    for(size_t i=0;i<length;i++)pkg[i]=u8(i^(i>>11));
    size_t sent=0,reads=0;std::string reply;
    auto start=std::chrono::steady_clock::now();
    auto producer=std::async(std::launch::async,[&]{
        return PairedTransfer("GAME","Example.nsp",length,[&](void* out,size_t size){
            const size_t n=std::min({size,size_t(16384),length-sent});
            memcpy(out,pkg.data()+sent,n);sent+=n;++reads;return int(n);
        },[&](const void* data,size_t n){reply.append(static_cast<const char*>(data),n);return true;});
    });
    InstallJob job;
    for(unsigned i=0;i<2000&&!TakeInstall(job);++i)std::this_thread::sleep_for(std::chrono::milliseconds(1));
    assert(job.stream&&job.size==length&&job.destination==nexus::Target::Usb);
    size_t offset=0;std::vector<u8> actual(262144);
    for(;;){
        uint64_t n=0;assert(!job.stream->Read(actual.data(),actual.size(),n,[]{return 0;}));if(!n)break;
        assert(offset+n<=length&&std::equal(actual.begin(),actual.begin()+n,pkg.begin()+offset));offset+=n;
    }
    assert(offset==length);job.stream->Complete(0);assert(producer.get()&&reply=="READY\nOK\n");
    FinishInstall(0);assert(fake::usb.files.empty()&&fake::sd.files.empty());
    auto elapsed=std::chrono::duration<double>(std::chrono::steady_clock::now()-start).count();
    std::cout<<"32 MiB paired install into mock consumer: "<<32/elapsed<<" MiB/s, "<<reads<<" TLS reads; verified bytes and completion.\n";
}
static void PairedInstallAndReview(){
    for(const auto target:{nexus::Target::Sd,nexus::Target::Internal,nexus::Target::Usb}){
    const bool usb=target==nexus::Target::Usb;
    Reset();mode=Mode::PairedWifi;fake::mounted=usb;
    areas.push_back(std::make_shared<Area>(usb?Use::InstallUsb:Use::InstallSd,usb?42:0));
    installFailed=true;
    const std::string name="Trails in the Sky 2nd Chapter";
    std::string upload(6,0);upload[0]=char(name.size());upload+=name;upload+="GAME";
    size_t pos=0;std::string reply;
    auto sender=std::async(std::launch::async,[&]{
        return PairedTransfer(usb?"GAMECARD":target==nexus::Target::Sd?"GAMESDCARD":"GAMEUSERCARD","Trails in the Sky 2nd Chapter [01007A2027548000][v0] (18.46 GB).nsz",4,
            [&](void* out,size_t n){n=std::min({n,size_t(2),upload.size()-pos});memcpy(out,upload.data()+pos,n);pos+=n;return int(n);},
            [&](const void* data,size_t n){reply.append(static_cast<const char*>(data),n);return true;});
    });
    InstallJob job;
    for(unsigned i=0;i<1000&&!TakeInstall(job);++i)std::this_thread::sleep_for(std::chrono::milliseconds(1));
    assert(job.stream&&job.display_name==name&&job.size==4&&job.generation==(usb?42:0)&&job.destination==target);
    char bytes[8]{};uint64_t got=0;
    assert(!job.stream->Read(bytes,4,got,[]{return 0;})&&got>0);
    size_t total=got;
    while(total<4){assert(!job.stream->Read(bytes+total,4-total,got,[]{return 0;})&&got);total+=got;}
    assert(!job.stream->Read(bytes+4,1,got,[]{return 0;})&&!got);
    assert(std::string(bytes,4)=="GAME");job.stream->Complete(0);
    assert(sender.get()&&reply=="CARD1\nREADY\nOK\n"&&fake::sd.files.empty()&&fake::usb.files.empty());
    FinishInstall(0);
    assert(fake::ncm_refs==0);
    }
    using namespace sphaira::nexusapp::exchange;
    std::string file="r-"+std::string(32,'a')+".request";
    assert(!ValidateWifiRequest(file));{std::ofstream out(file);out<<"other\tgame\n";}assert(!ValidateWifiRequest(file));
    {std::ofstream out(file);out<<"abc\tbad-key\n";}assert(!ValidateWifiRequest(file));
    {std::ofstream out(file);out<<"abc\tgame\n";}auto request=ValidateWifiRequest(file);assert(request);
    QueueWifiReview(*request);assert(WifiReviewPending()&&TakeWifiReview()->item.application==1234&&!WifiReviewPending());
    offered_nros["nro:0:file"]=std::make_shared<MockPort>(MockPort{"Demo",true});
    {std::ofstream out(file);out<<"abc\tnro:0:file\n";}assert(ValidateWifiRequest(file)->nro==offered_nros.at("nro:0:file"));
    for(auto id:{"nro:0:folder","/switch","/switch/demo.nro"}){std::ofstream(file)<<"abc\t"<<id<<"\n";assert(!ValidateWifiRequest(file));}
    std::remove(file.c_str());
}
static void PairedGameRemoval(){
    using namespace sphaira::nexusapp::exchange;
    const auto valid=std::string(32,'a');
    session=valid;
    mode=Mode::PairedWifi;
    auto call=[](std::string_view op,const std::string& path){
        std::string reply;
        const bool ok=PairedTransfer(op,path,0,[](void*,size_t){return 0;},[&](const void* bytes,size_t n){
            reply.append(static_cast<const char*>(bytes),n);return true;
        });
        return ok?reply:"ERR";
    };
    const std::string review(64,'a'), nonce(32,'c');
    assert(call("BROWSESD","/")=="SD\n");
    assert(call("MODREMOVE",review+"/"+nonce)=="ERR");
    assert(call("MODLIST","")=="DATA 7\nNXMOD1\n");
    assert(call("MODREMOVE",review+"/"+nonce)=="ACCEPTED\n");
    auto mod=nexus::directupload::links.Take();assert(mod&&mod->remove_mod&&mod->folder==review);
    nexus::directupload::links.Finish("DONE");
    const std::string spec="COPY|SD|1|F|4|/file|USB|42|/out";
    assert(call("FILEPASTE","bad|"+spec)=="ERR");
    assert(call("FILEPASTE",std::string(32,'b')+"|"+spec)=="ACCEPTED\n");
    auto paste=nexus::directupload::links.Take();assert(paste&&paste->paste&&paste->folder==spec);
    nexus::directupload::links.Finish("DONE");
    const auto delete_nonce=std::string(32,'e');
    assert(call("FILEREMOVE","short|invalid")=="ERR");
    assert(call("FILEREMOVE",delete_nonce+"|review")=="ACCEPTED\n");
    auto remove_file=nexus::directupload::links.Take();assert(remove_file&&remove_file->remove_file&&!remove_file->paste);
    nexus::directupload::links.Finish("DONE");
    assert(call("FILEREMOVE",delete_nonce+"|review")=="ERR");
    for(int i=0;i<3;++i){
        auto target=static_cast<Target>(i);
        auto key="game:"+std::to_string(i)+":0100000000010000";
        auto nonce=std::string(32,char('a'+i));
        offered[key]={CleanupKind::Game,target,0x0100000000010000ULL,i==2?42u:0u};
        auto path=nonce+"/"+valid+"/"+key;
        assert(call("REMOVEGAME",nonce+"/"+std::string(32,'0')+"/"+key)=="ERR");
        assert(call("REMOVEGAME",nonce+"/"+valid+"/ticket:bad")=="ERR");
        if(i==2){offered[key].generation=0;assert(call("REMOVEGAME",path)=="ERR");offered[key].generation=42;}
        installBusy=true;
        assert(call("REMOVEGAME",path)=="BUSY\n" && !PairedRemovalBusy());
        installBusy=false;jobs.emplace_back();
        assert(call("REMOVEGAME",path)=="BUSY\n" && !PairedRemovalBusy());
        jobs.clear();
        assert(call("REMOVEGAME",path)=="ACCEPTED\n");
        assert(call("REMOVESTATUS",nonce)=="PENDING\n"&&call("REMOVESTATUS",std::string(32,'f'))=="UNKNOWN\n");
        assert(call("REMOVEGAME",path)=="ERR"&&call("LIB","library.tsv")=="ERR");
        const auto selected=TakePairedRemoval();
        assert(selected && selected->target==target && selected->application==0x0100000000010000ULL && !TakePairedRemoval());
        CancelPendingRemoval();assert(PairedRemovalBusy());
        FinishPairedRemoval(i==1?"STOPPED 00000042":"DONE");
        assert(call("REMOVESTATUS",nonce)==(i==1?"STOPPED 00000042\n":"DONE\n"));
        assert(call("REMOVEGAME",path)=="ERR");
    }
    auto key="game:0:selected";auto n=std::string(32,'d');auto path=n+"/"+valid+"/"+key;
    offered[key]={CleanupKind::Game,Target::Sd,0x05004e584d470000ULL,0};assert(call("REMOVEGAME",path)=="ERR");
    offered[key].application=123;assert(call("REMOVEGAME",path)=="ACCEPTED\n");
    CancelPendingRemoval();assert(!TakePairedRemoval()&&call("REMOVESTATUS",n)=="CANCELLED\n");
    std::cout<<"Paired game removal: SD/internal/USB selection, receipt, stale sessions, duplicate and cancelled commands passed\n";
}
static void DirectPlayUploads(){
    Reset();mode=Mode::PairedWifi;pairedUsbGeneration=42;
    const std::string folder="0100123400000000/Example [0100123400000000]/";
    const std::string item="0100123400000000 [v0].nsp",bytes="GAME",nonce(32,'b');
    const std::string dest="/Games/Example [0100123400000000]/"+item;
    u8 digest[32];SHA256(reinterpret_cast<const u8*>(bytes.data()),bytes.size(),digest);
    const auto path=folder+nexus::directupload::Hex(digest,32)+"/"+item;
    std::function<void(size_t)> onRead;
    auto call=[&](std::string op,std::string name,u64 size,std::string payload){
        size_t pos{};std::string reply;
        bool ok=PairedTransfer(op,name,size,[&](void* b,size_t n){if(onRead)onRead(pos);n=std::min(n,payload.size()-pos);memcpy(b,payload.data()+pos,n);pos+=n;return int(n);},
            [&](const void* b,size_t n){reply.append(static_cast<const char*>(b),n);return true;});
        return ok?reply:"ERR";
    };
    {
        using namespace nexus;
        const std::string job(32,'a'),challenge(16,'b'),digest(64,'c'),plan="check the frame";
        assert(call("NASCAPS","",0,"").find("PCSCAN1")!=std::string::npos);
        assert(call("NASPLAN",job,plan.size(),"x")=="ERR" && !directupload::links.Busy());
        assert(call("NASPLAN",job,pcscan::MaxPlan+1,"")=="ERR" && !directupload::links.Busy());
        assert(call("NASPLAN",job,plan.size(),plan)=="READY\nACCEPTED\n");
        auto work=directupload::links.Take();
        assert(work && work->folder==job+"|NASPLAN|"+plan && work->network_job && !work->network_read);
        assert(pcscan::mailbox.Begin(job,challenge,0,1024,4194304,9000));
        assert(call("DIRECTSTATUS",job,0,"")=="HASH "+challenge+" 0 1024 4194304 9000\n");
        assert(call("NASANSWER",nonce+"|"+challenge+"|WAIT",0,"")=="ERR");
        assert(call("NASANSWER",job+"|"+challenge+"|"+digest+"|"+digest,0,"")=="OK\n");
        pcscan::ResultPair result;
        assert(pcscan::mailbox.Poll(result)==1 && result.whole[1]==0xcc);
        pcscan::mailbox.End();directupload::links.Finish("DONE");
        assert(call("NASFINISH",std::string(32,'f'),0,"")=="ACCEPTED\n");
        auto end=directupload::links.Take();
        assert(end && end->folder.ends_with("|NASFINISH|"));
        directupload::links.Finish("DONE");
    }
    assert(call("DIRECTFILE",path,4,"GA")=="ERR" && fake::usb.files.empty());
    assert(call("DIRECTFILE",path,4,"FAIL")=="READY\nHASH\n" && fake::usb.files.empty());
    assert(call("DIRECTFILE",path,4,"GAME")=="READY\nOK\n" && fake::usb.files.size()==1);
    assert(call("DIRECTFILE",path,4,"")=="CHECKING\nOK\n");
    // Multiple full write buffers and a short tail exercise handoff and cancellation.
    constexpr size_t block=1024*1024;
    std::string large(3*block+37,'A');
    for(size_t i=0;i<large.size();++i)large[i]=char((i/block+i%251)%113);
    u8 hash[32]; SHA256(reinterpret_cast<const u8*>(large.data()),large.size(),hash);
    auto largePath=folder+nexus::directupload::Hex(hash,32)+"/"+item;
    fake::usb.files.erase(dest);
    auto writes=fake::usb.writes;
    // A serial implementation would stall at the first write and fail this test.
    std::promise<void> secondRead;auto reading=secondRead.get_future();
    fake::first_usb_write=[&]{assert(reading.wait_for(std::chrono::seconds(3))==std::future_status::ready);};
    onRead=[&](size_t offset){if(offset==block)secondRead.set_value();};
    assert(call("DIRECTFILE",largePath,large.size(),large)=="READY\nOK\n");
    onRead={};fake::first_usb_write={};
    assert(fake::usb.writes-writes==4 && fake::usb.files.at(dest)==std::vector<u8>(large.begin(),large.end()));
    assert(call("DIRECTFILE",largePath,large.size(),"")=="CHECKING\nOK\n" && fake::usb.writes-writes==4);
    fake::usb.files.erase(dest);
    assert(call("DIRECTFILE",largePath,large.size(),large.substr(0,block+17))=="ERR" && fake::usb.files.empty());
    auto wrong=large;wrong.back()^=1;
    assert(call("DIRECTFILE",largePath,large.size(),wrong)=="READY\nHASH\n" && fake::usb.files.empty());
    fake::fail_write=true;
    assert(call("DIRECTFILE",largePath,large.size(),large)=="ERR" && fake::usb.files.empty());
    fake::fail_write=false;fail_worker_start=true;
    assert(call("DIRECTFILE",largePath,large.size(),large)=="READY\nOK\n");
    assert(fake::usb.files.at(dest)==std::vector<u8>(large.begin(),large.end()));
    fail_worker_start=false;
    fake::usb.files.erase(dest);
    assert(call("DIRECTFILE",path,4,"GAME")=="READY\nOK\n");
    const std::string title="0100123400000000",bundle(32,'a');
    const auto fileHash=nexus::directupload::Hex(digest,32);
    const auto mod=title+"/"+bundle+"/";
    assert(call("MODFILE","0100000000000001/"+bundle+"/"+fileHash+"/romfs/asset",4,"GAME")=="TITLE\n");
    assert(call("MODFILE",mod+fileHash+"/romfs/../flags/boot2.flag",4,"GAME")=="ERR");
    assert(call("MODFILE",mod+fileHash+"/flags/boot2.flag",4,"GAME")=="ERR");
    assert(call("MODFILE",mod+fileHash+"/romfs/asset",4,"GAME")=="READY\nOK\n");
    assert(call("MODFILE",mod+fileHash+"/romfs/asset",4,"")=="CHECKING\nOK\n");
    const auto file="/NexusMods/"+bundle+"/atmosphere/contents/"+title+"/romfs/asset";
    assert(fake::usb.files.at(file)==std::vector<u8>({'G','A','M','E'}));
    const std::string modNonce(32,'c');
    assert(call("MODAPPLY",mod+modNonce,0,"")=="ACCEPTED\n");
    auto modJob=nexus::directupload::links.Take();assert(modJob&&modJob->mod&&modJob->generation==42);
    nexus::directupload::links.Finish("DONE");
    assert(call("DIRECTSTATUS",modNonce,0,"")=="DONE\n");
    std::string index="NXLIB1\nG\t"+title+"\t2\tExample™\nP\t"+title+"\t/Games/Example/base.xci\nT\t"+std::string(32,'a')+"\n";
    nexus::sharedlibrary::Games catalog;assert(nexus::sharedlibrary::Parse(index,catalog));
    assert(catalog.at(0x0100123400000000ULL).paths.size()==1&&catalog.begin()->second.usb);
    for(auto invalid:{"NXLIB1\nG\t0100000000000001\t2\tSYS\n","NXLIB1\nT\tsecret\n","NXLIB1\nP\t0100123400000000\t/Games/a/../b.nsp\n"})
        assert(!nexus::sharedlibrary::Parse(invalid,catalog));
    SHA256(reinterpret_cast<const u8*>(index.data()),index.size(),digest);
    auto ih=nexus::directupload::Hex(digest,32),name="20261201-120000-"+ih.substr(0,8)+".nxi";
    assert(call("INDEXFILE",ih+"/"+name,index.size(),index)=="READY\nOK\n");
    assert(call("INDEXFILE",ih+"/"+name,index.size(),"")=="CHECKING\nOK\n");
    assert(call("INDEXFILE",ih+"/../else",index.size(),index)=="ERR");
    std::cout<<"Shared library export, mod storage containment, registration receipt and repeat upload passed\n";
    fake::usb.files.at(dest)[2]='X';
    assert(call("DIRECTFILE",path,4,"")=="CHECKING\nCONFLICT\n"&&fake::usb.files.at(dest)[2]=='X');
    assert(call("DIRECTFILE",path+"/../else",4,"GAME")=="ERR");
    assert(call("DIRECTLINK",folder+nonce,0,"")=="ACCEPTED\n"&&call("DIRECTSTATUS",nonce,0,"")=="PENDING\n");
    auto link=nexus::directupload::links.Take();assert(link&&link->generation==42&&link->family==0x0100123400000000ULL);
    nexus::directupload::links.Finish("DONE");assert(call("DIRECTSTATUS",nonce,0,"")=="DONE\n");
    areas.push_back(std::make_shared<Area>(Use::InstallUsb,42));fake::mounted=false;
    assert(call("GAME","demo.nsz",4,"GAME")=="USB-CHANGED\n");
    std::cout<<"Direct uploads passed for committed, interrupted, conflicting and retried transfers, HOME receipts and unavailable media\n";
}
namespace socket_fixture {
constexpr int MBEDTLS_ERR_NET_RECV_FAILED=-10,MBEDTLS_ERR_NET_SEND_FAILED=-11;
std::vector<unsigned char> wire;
size_t consumed{},calls{};int at_end{};
int bsdRecv(int,unsigned char* out,size_t n,int){
    ++calls;n=std::min({n,size_t(7919),wire.size()-consumed});if(!n)return at_end;
    std::memcpy(out,wire.data()+consumed,n);consumed+=n;return int(n);
}
int bsdSend(int,const unsigned char*,size_t n,int){return int(n);}
// SOCKET_INPUT_PRODUCTION
void Test(){
    wire.resize(131113);
    for(size_t i=0;i<wire.size();++i)wire[i]=static_cast<unsigned char>(i%251);
    size_t direct_calls{};
    for(bool buffered:{false,true}){
        consumed=calls=0;at_end=0;
        SocketInput socket{0,nullptr,0,0};
        if(buffered)socket.buffer=std::make_unique<unsigned char[]>(SocketInput::Capacity);
        std::vector<unsigned char> output(wire.size());size_t used=0;
        assert(ReadSocket(&socket,output.data(),0)==0 && !calls);
        while(used<output.size()){
            for(size_t request:{size_t(5),size_t(1024)}){
                if(used==output.size())break;
                int n=ReadSocket(&socket,output.data()+used,std::min(request,output.size()-used));
                assert(n>0 && size_t(n)<=request);used+=n;
            }
        }
        assert(output==wire);
        assert(ReadSocket(&socket,output.data(),1)==0);
        at_end=-1;assert(ReadSocket(&socket,output.data(),1)==MBEDTLS_ERR_NET_RECV_FAILED);
        if(buffered)assert(calls<direct_calls);else direct_calls=calls;
    }
}
}
int main(){socket_fixture::Test();LargePairedInstall();DirectPlayUploads();PairedInstallAndReview();PairedGameRemoval();CleanupTests();
 Reset();areas.push_back(std::make_shared<Area>(Use::PortsSd,0));
 std::string replies;auto send=[&](const void* b,size_t n){replies.append(static_cast<const char*>(b),n);return true;};
 auto read=[](void* b,size_t n){memset(b,0x41,n);return int(n);};
 assert(PairedTransfer("MKSD","Example",0,read,send));
 assert(PairedTransfer("PORTSD","Example/main.nro",4,read,send));
 assert(replies=="OK\nREADY\nOK\n");
 assert(!PairedTransfer("PORTSD","../other/main.nro",1,read,send));
 assert(!PairedTransfer("DELETE","Example/main.nro",0,read,send));
 assert(!PairedTransfer("LIB","unexpected",0,read,send));
 StreamingTests();
 for(auto use:{Use::InstallSd,Use::InstallUsb}){
  Reset();areas.push_back(std::make_shared<Area>(use,use==Use::InstallUsb?42:0));
  for(const auto* ext:{"nsp","NSZ","xci","XCZ"}){
   File* f{};const auto path=FtpPath(use,std::string("Game update.")+ext);assert(staged_open(&f,path.c_str(),FtpVfsOpenMode_WRITE)==0&&f);
   assert(jobs.empty()&&bridge_write(&f,"test-data",9)==9);assert(jobs.empty());
   assert(bridge_finish(&f)==0&&!f&&jobs.size()==1);
   auto live=activity::Get().Read();assert(live.queued==1&&!live.installing&&live.upload.bytes==9);
   InstallJob job;assert(TakeInstall(job));assert(job.usb==(use==Use::InstallUsb)&&job.generation==(job.usb?42:0)&&job.size==9);
   live=activity::Get().Read();assert(live.installing&&live.queued==0&&live.install_target==(job.usb?"USB":"SD"));
   const auto before=live.installed;FinishInstall(0);assert(activity::Get().Read().installed==before+1);
   auto& disk=job.usb?fake::usb:fake::sd;assert(disk.files.contains(job.path)&&!disk.files.contains(job.path+".partial"));
  }
  assert((use==Use::InstallUsb?fake::sd:fake::usb).files.empty());
  for(const auto* leaf:{"bad.exe","../game.nsp","folder/game.nsp","game.nsp.partial",InstallGuideName}){File* f{};assert(staged_open(&f,FtpPath(use,leaf).c_str(),FtpVfsOpenMode_WRITE)<0&&!f);}
  // The readable guide is virtual, immutable, seekable and never queued.
  const auto calls=fake::sd.reads+fake::usb.reads;File* f{};const auto guide=FtpPath(use,InstallGuideName);
  assert(staged_open(&f,guide.c_str(),FtpVfsOpenMode_READ)==0);char text[4096]{};const auto n=bridge_read(&f,text,sizeof(text));assert(n>0&&std::string(text,n).find("Drag and drop")!=std::string::npos);
  assert(bridge_seek(&f,nullptr,0,0)==0&&bridge_read(&f,text,4)==4&&memcmp(text,"NEXU",4)==0);
  assert(bridge_write(&f,"x",1)<0);assert(bridge_close(&f)==0&&jobs.empty()&&fake::sd.reads+fake::usb.reads==calls);
  struct stat st{};assert(bridge_stat(guide.c_str(),&st)==0&&S_ISREG(st.st_mode)&&st.st_size>0);
  Dir* d{};assert(bridge_opendir(&d,FtpPath(use).c_str())==0);assert(std::string(bridge_readdir(&d,nullptr))==InstallGuideName);assert(bridge_dirlstat(&d,nullptr,nullptr,&st)==0&&S_ISREG(st.st_mode));assert(bridge_closedir(&d)==0);
 }
 // Failed, aborted and unplugged USB uploads never enqueue or fall back to SD.
 // A completed package or old .partial must not block another FTP install.
 for(auto use:{Use::InstallSd,Use::InstallUsb})for(int old=0;old<3;++old){
  Reset();auto a=std::make_shared<Area>(use,use==Use::InstallUsb?42:0);areas.push_back(a);
  auto& disk=use==Use::InstallUsb?fake::usb:fake::sd;
  const auto original=std::string(Base(use))+"/FIFA Street 2.nsp";
  const std::vector<u8> retained{'o','l','d'};
  if(old!=1)disk.files[original]=retained;
  if(old!=0)disk.files[original+".partial"]=retained;
  // The first numbered name is also occupied, so both entries must be checked.
  disk.files[RetryUploadPath(original,1)+".partial"]=retained;
  const auto before=disk.files;
  File* f{};assert(staged_open(&f,FtpPath(use,"FIFA Street 2.nsp").c_str(),FtpVfsOpenMode_WRITE)==0);
  assert(f->path==RetryUploadPath(original,2));
  assert(bridge_write(&f,"new-data",8)==8&&bridge_finish(&f)==0);
  assert(jobs.size()==1&&jobs.front().path==RetryUploadPath(original,2)&&jobs.front().usb==(use==Use::InstallUsb));
  for(const auto& [name,bytes]:before)assert(disk.files.at(name)==bytes);
  const auto live=activity::Get().Read();assert(live.errors==0&&live.uploaded==1&&live.queued==1);
  assert(std::any_of(live.lines.begin(),live.lines.end(),[](const auto& l){return l.text.find("Existing upload kept")!=l.text.npos;}));
 }
 // A second upload of the same name must not modify an active or queued file.
 Reset();areas.push_back(std::make_shared<Area>(Use::InstallUsb,42));File* first{};File* second{};
 const auto same=FtpPath(Use::InstallUsb,"Same.nsp");
 assert(staged_open(&first,same.c_str(),FtpVfsOpenMode_WRITE)==0);
 assert(bridge_write(&first,"one",3)==3);
 assert(staged_open(&second,same.c_str(),FtpVfsOpenMode_WRITE)==0&&first->path!=second->path);
 assert(bridge_write(&second,"two",3)==3);
 assert(bridge_finish(&second)==0&&bridge_finish(&first)==0&&jobs.size()==2);
 const auto queued=jobs.front().path;InstallJob installing;assert(TakeInstall(installing));
 File* third{};assert(staged_open(&third,same.c_str(),FtpVfsOpenMode_WRITE)==0&&third->path!=queued);
 assert(bridge_write(&third,"three",5)==5&&bridge_finish(&third)==0);FinishInstall(0);
 assert(fake::usb.files.at(queued)==std::vector<u8>({'t','w','o'}));
 // Simultaneous STOR opens serialize the USB check/create sequence, including
 // firmware where CreateFile would otherwise replace an existing partial.
 Reset();areas.push_back(std::make_shared<Area>(Use::InstallUsb,42));File* concurrent[2]{};
 std::thread upload_a([&]{assert(staged_open(&concurrent[0],same.c_str(),FtpVfsOpenMode_WRITE)==0);});
 std::thread upload_b([&]{assert(staged_open(&concurrent[1],same.c_str(),FtpVfsOpenMode_WRITE)==0);});
 upload_a.join();upload_b.join();assert(concurrent[0]->path!=concurrent[1]->path);
 for(auto& file:concurrent){assert(bridge_write(&file,"data",4)==4);assert(bridge_finish(&file)==0);}
 assert(jobs.size()==2&&fake::usb.files.size()==2&&fake::sd.files.empty());
 Reset();areas.push_back(std::make_shared<Area>(Use::InstallUsb,42));fake::mounted=false;File* absent{};
 assert(staged_open(&absent,same.c_str(),FtpVfsOpenMode_WRITE)<0&&!absent);
 assert(fake::usb.creates==0&&fake::sd.creates==0&&activity::Get().Read().errors==1);
 // An interrupted retry keeps its new partial file, leaving the earlier one alone.
 Reset();areas.push_back(std::make_shared<Area>(Use::InstallUsb,42));
 const auto retryBase=std::string(Base(Use::InstallUsb))+"/Retry.nsp";
 fake::usb.files[retryBase+".partial"]={'o','l','d'};
 File* retry{};assert(staged_open(&retry,FtpPath(Use::InstallUsb,"Retry.nsp").c_str(),FtpVfsOpenMode_WRITE)==0);
 assert(bridge_write(&retry,"new",3)==3&&bridge_close(&retry)==0);
 assert(fake::usb.files.at(retryBase+".partial")==std::vector<u8>({'o','l','d'}));
 assert(fake::usb.files.contains(RetryUploadPath(retryBase,1)+".partial")&&jobs.empty());
 // Ordinary file/save transfer folders retain their existing no-overwrite policy.
 Reset();areas.push_back(std::make_shared<Area>(Use::FilesUsb,42));fake::usb.files[std::string(Root)+"/Keep.txt"]={'k'};
 File* ordinary{};assert(staged_open(&ordinary,FtpPath(Use::FilesUsb,"Keep.txt").c_str(),FtpVfsOpenMode_WRITE)<0&&!ordinary);
 assert(fake::usb.files.size()==1);
 // Exhausted candidates produce one clear error, not a rewrite or infinite loop.
 Reset();areas.push_back(std::make_shared<Area>(Use::InstallUsb,42));
 const auto full=std::string(Base(Use::InstallUsb))+"/Full.nsp";
 for(unsigned n=0;n<100;++n)fake::usb.files[RetryUploadPath(full,n)]={'k'};
 File* blocked{};assert(staged_open(&blocked,FtpPath(Use::InstallUsb,"Full.nsp").c_str(),FtpVfsOpenMode_WRITE)<0&&!blocked);
 assert(fake::usb.files.size()==100&&activity::Get().Read().errors==1);
 const auto longPath=std::string(Base(Use::InstallUsb))+"/"+std::string(230,'a')+"\xe7\x95\x8c.NSP";
 const auto numbered=RetryUploadPath(longPath,99);const auto slash=numbered.find_last_of('/');
 assert(numbered.size()-slash-1<=240&&numbered.ends_with(" (upload 100).NSP"));
 assert(nexus::package::Supported(numbered));
 for(int failure=0;failure<5;++failure){Reset();areas.push_back(std::make_shared<Area>(Use::InstallUsb,42));File* f{};assert(staged_open(&f,FtpPath(Use::InstallUsb,"abort.nsp").c_str(),FtpVfsOpenMode_WRITE)==0);
  if(failure==1)fake::fail_write=true;if(failure==2)fake::fail_flush=true;if(failure==3)fake::fail_rename=true;if(failure==4)++fake::generation;
  const auto wrote=bridge_write(&f,"hello",5);if(failure==1||failure==4)assert(wrote<0);else assert(wrote==5);
  if(failure==0)assert(bridge_close(&f)==0);else assert(bridge_finish(&f)<0);
  assert(!f&&jobs.empty()&&fake::sd.files.empty()&&fake::usb.files.contains(std::string(Base(Use::InstallUsb))+"/abort.nsp.partial"));
  const auto live=activity::Get().Read();assert(!live.uploaded&&!live.queued&&!live.installed&&live.errors==1);
 }
 // Cable/MTP uses the same upload owner with an announced size.
 for(bool complete:{false,true}){Reset();mode=Mode::Cable;Area sd(Use::InstallSd,0);const auto path=std::string(Base(Use::InstallSd))+"/Cable.nsp";
  assert(sd.Create(path,9)==0);File* file{};assert(sd.Open(path,true,9,&file)==0);assert(sd.Write(file,0,"test-data",9)==0);
  auto live=activity::Get().Read();assert(live.upload.expected==9&&live.upload.bytes==9&&live.installed==0);
  assert(sd.Close(file,complete)==0);live=activity::Get().Read();assert(live.uploaded==unsigned(complete)&&live.queued==unsigned(complete)&&live.errors==unsigned(!complete));
  if(complete){InstallJob job;assert(TakeInstall(job));FinishInstall(0x1759);live=activity::Get().Read();assert(!live.installed&&live.errors==1&&installFailed);assert(!TakeInstall(job));}
 }
 Reset();areas.push_back(std::make_shared<Area>(Use::InstallUsb,0));assert(areas[0]->Prepare()==0);File* f{};
 assert(staged_open(&f,FtpPath(Use::InstallUsb,"game.nsp").c_str(),FtpVfsOpenMode_WRITE)<0&&!f&&fake::sd.files.empty()&&fake::usb.files.empty());
 assert(staged_open(&f,FtpPath(Use::InstallUsb,InstallGuideName).c_str(),FtpVfsOpenMode_READ)==0);char text[4096]{};const auto got=bridge_read(&f,text,sizeof(text));assert(std::string(text,got).find("NOT READY")!=std::string::npos);assert(bridge_close(&f)==0);
 Dir* d{};assert(bridge_opendir(&d,FtpPath(Use::InstallUsb).c_str())==0);assert(bridge_readdir(&d,nullptr));assert(!bridge_readdir(&d,nullptr));assert(bridge_closedir(&d)==0);
 // Missing USB must be explained, never caused by an unopened NCM session.
 Reset();assert(ProbeUsb()==42&&fake::ncm_opens==1&&fake::ncm_closes==1&&!fake::ncm_refs&&usbProblem.empty());
 for(int failure=0;failure<5;++failure){Reset();if(failure==0)fake::ncm_error=71;if(failure==1)fake::firmware_error=72;if(failure==2)fake::mutation_error=73;if(failure==3)fake::query_error=74;if(failure==4)fake::mounted=false;
  assert(!ProbeUsb()&&!usbProblem.empty()&&!fake::ncm_refs&&fake::ncm_opens==1&&fake::ncm_closes==(failure?1:0));}
 assert(FtpNativePath("/3 - SD Card Files:/switch/test.nro")=="sdmc:/switch/test.nro");
 assert(FtpNativePath("5 - Export Installed Games:/Title/base.nsp")=="games:/Title/base.nsp");
 assert(FtpNativePath("3 - SD Card Files:bad")=="3 - SD Card Files:bad");
 assert(FtpNativePath("2 - Install to USB:/game.nsp")=="2 - Install to USB:/game.nsp");
 for(auto use:{Use::FilesSd,Use::FilesUsb,Use::InstallSd,Use::InstallUsb,Use::SaveDownloads,Use::SaveUploads})assert(strlen(VolumeName(use))+2<=32);
 assert(strlen(FtpGamesName)+2<=32);
 std::cout<<"PC transfer production tests: SD/USB routing, all package formats, virtual guide reads, immutable help, NCM lifetime, abort/error/unplug isolation and FTP aliases passed\n";
}
