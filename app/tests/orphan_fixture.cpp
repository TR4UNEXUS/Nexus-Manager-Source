#include "nexus/game_cleanup_core.hpp"
#include <algorithm>
#include <cassert>
#include <memory>
#include <cstdio>
#include <string>
using u8=uint8_t;using u64=uint64_t;using Result=unsigned;
namespace core=nexus::cleanup;
using Id=core::Id;using Rights=Id;
enum class Target{Sd,Usb,Internal};
constexpr Result Invalid=1;
namespace nexus {constexpr Result Unavailable=2;}
#define R_TRY(x) do{Result r=(x);if(r)return r;}while(false)
#define R_UNLESS(x,e) do{if(!(x))return e;}while(false)
struct End{bool& flag;~End(){if(flag)assert(crypto_open--==1);} static int crypto_open;};int End::crypto_open{};
#define ON_SCOPE_EXIT(...) End end{crypto}
unsigned splCryptoInitialize(){End::crypto_open++;return 0;}
namespace namespace_keys {struct Keys{};unsigned parse_keys(Keys&,bool){return 0;}}namespace keys=namespace_keys;
namespace fs{using FsPath=int[1];}
namespace ncm{struct PackagedContentMeta{};}
struct NcmPackagedContentInfo{struct{Id content_id;}info;};
namespace nca{
constexpr int ContentType_Meta=1,ContentType_PublicData=5;
struct Header{u64 program_id,size;int content_type;bool decoded;bool IsValid()const{return decoded;}};
Result DecryptHeader(const void*,keys::Keys&,Header& h){h.decoded=true;return 0;}
}
struct File{Id id;u64 size;};
struct Inventory{std::map<Id,File> files;std::vector<core::Reference> references;u64 generation{};bool usb_unknown{};};
struct TicketRemovalState{};enum class CleanupKind{Content};
struct CleanupItem{CleanupKind kind;Target target;u64 application,generation,bytes;Id content;std::string name,reason;};struct CleanupScan{std::vector<CleanupItem> items;};
namespace ui{struct ProgressBox{};}
Inventory live;std::map<Id,nca::Header> headers;std::set<Id> routes;bool bad_meta=false,changed=false;
constexpr u64 game=0x0100000000023000;
Id I(u8 i){return {i};}Id Identity(Id i){return i;}
Result ReadInventory(ui::ProgressBox*,Target,Inventory& o,bool placeholders){assert(!placeholders);o=live;return 0;}
std::set<Id> PhysicalIds(const Inventory& v){std::set<Id>s;for(auto& [id,file]:v.files)s.insert(id);return s;}
Result ReadUsbRoutingContent(std::set<Id>& s){s=routes;return 0;}
struct Session{explicit Session(ui::ProgressBox*){}int storage{};u64 generation{};Result Open(Target,bool){generation=live.generation;return 0;}Result Check(){return changed?2:0;}};
void RememberRegistrations(const Inventory&,TicketRemovalState&){}
std::string TicketName(const Rights&,const TicketRemovalState&){return "Example game";}
Result ReadContent(Target,int,const Id& id,u64,u64,void* h,size_t bytes){assert(bytes==sizeof(nca::Header));*static_cast<nca::Header*>(h)=headers.at(id);return 0;}
Result ncmContentStorageGetPath(int*,int* path,size_t,const Id* id){*path=(*id)[0];return 0;}
namespace nca{Result ParseCnmt(fs::FsPath, u64,ncm::PackagedContentMeta&,std::vector<u8>&,std::vector<NcmPackagedContentInfo>& members){members={{{I(3)}}};return bad_meta?1:0;}}
 // SCAN_PRODUCTION
int main(){
    live.generation=42;
    for(int i=1;i<=6;i++){auto id=I(i);live.files[id]={id,2048};headers[id]={game,2048,0,false};}
    headers[I(6)].content_type=nca::ContentType_Meta;
    headers[I(5)].program_id=0x010000000000001f;
    live.references={{game,{I(1)}}};routes={I(2)};
    CleanupScan scan;ui::ProgressBox p;
    assert(!ScanUnlinkedContent(&p,Target::Sd,scan)&&scan.items.size()==1&&scan.items[0].content==I(4));
    assert(scan.items[0].name=="Example game" && scan.items[0].bytes==2048 && scan.items[0].generation==42);
    live.references[0].content.insert(I(2));
    assert(!ScanUnlinkedContent(&p,Target::Internal,scan)&&scan.items.size()==1&&scan.items[0].content==I(4));
    bad_meta=true;assert(ScanUnlinkedContent(&p,Target::Sd,scan)!=0&&scan.items.empty());bad_meta=false;
    changed=true;assert(ScanUnlinkedContent(&p,Target::Usb,scan)!=0&&scan.items.empty());changed=false;
    live.usb_unknown=true;assert(ScanUnlinkedContent(&p,Target::Usb,scan)!=0&&scan.items.empty());
    assert(End::crypto_open==0);
    puts("Orphan scan keeps registered NCAs, USB maps, foreign manifests and system titles. Unreadable metadata and changed media yield no candidates.");
}

