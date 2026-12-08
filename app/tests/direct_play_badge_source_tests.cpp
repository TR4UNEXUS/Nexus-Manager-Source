// Exercise the Switch badge resolver using fixture HOME records and physical stores.
#include "nexus/direct_play_badge.hpp"
#include "nexus/network_play_route.hpp"
#include "nexus/network_sd_member.hpp"
#include <openssl/sha.h>
#include <cassert>
#include <cstdio>
#include <filesystem>
#include <vector>
using u8=std::uint8_t;using u64=std::uint64_t;using s64=std::int64_t;using Result=int;
constexpr int Invalid=10,NcmContentMetaType_Application=128,NcmStorageId_SdCard=5,NcmStorageId_BuiltInUser=4,NcmContentType_Program=1;
#define R_TRY(expr) do{auto result=(expr);if(result)return result;}while(false)
#define R_UNLESS(cond,result) do{if(!(cond))return result;}while(false)
#define ON_SCOPE_EXIT(expr)
#define MAKERESULT(a,b) ((a)+((b)<<9))
void sha256CalculateHash(u8* out,const void* data,size_t n){assert(SHA256(static_cast<const u8*>(data),n,out));}
struct NcmContentId{u8 bytes[16];};struct NcmContentStorage{};struct NcmContentMetaDatabase{};
namespace ncm{struct Key{int type;u64 id;};struct ContentStorageRecord{Key key;int storage_id;};}
constexpr u64 app=0x0100123412340000;
std::vector<ncm::ContentStorageRecord> live;
NcmContentId program{{1}};
nexus_sdnet::Member sd_member;
s64 native_size{};
std::string usb_package;Result usb_rc{},query_rc{};bool connected=true;unsigned caps=nexus_badge::SourceCapability;
namespace ns{Result GetApplicationRecords(u64 id,auto& out){assert(id==app);out=live;return 0;}}
namespace nexus{
constexpr int Unavailable=15;
enum class Target{Sd};
struct Status{unsigned reserved;u64 generation;bool Available()const{return connected;}};
struct Client{
 Result Query(Status& s){s={caps,101};return query_rc;}
 Result RegisteredPackagePath(u64 gen,const std::string& path,std::string& out){assert(connected && gen==101 && path=="registered");out=usb_package;return usb_rc;}
};}
Result ncmOpenContentMetaDatabase(NcmContentMetaDatabase*,int storage){assert(storage==NcmStorageId_SdCard);return 0;}
Result ncmContentMetaDatabaseGetContentIdByTypeAndIdOffset(NcmContentMetaDatabase*,NcmContentId* out,const ncm::Key* k,int type,u8 off){
 assert(k->id==app && k->type==128 && type==NcmContentType_Program && off==0);*out=program;return 0;
}
Result OpenStorage(nexus::Target,NcmContentStorage&){return 0;}
Result ncmContentStorageHas(NcmContentStorage*,bool* has,NcmContentId*){*has=native_size!=0;return 0;}
Result ncmContentStorageGetSizeFromContentId(NcmContentStorage*,s64* n,NcmContentId*){*n=native_size;return 0;}
Result ncmContentStorageReadContentIdFile(NcmContentStorage*,void* out,size_t n,NcmContentId*,size_t off){
 assert(n==sizeof(sd_member) && off==nexus_sdnet::HeaderBytes);std::memcpy(out,&sd_member,n);return 0;
}
std::string CanonicalUsbContentPath(const NcmContentId& id){assert(!std::memcmp(&id,&program,16));return "registered";}
#include "../sphaira/source/nexus/direct_play_badge_source.inc"
std::string route(bool nfs){
 netplay::Route r{};r.version=1;r.nfs=nfs;r.size=16384;
 assert(netplay::Set(r.profile,"Fixture") && netplay::Set(r.host,"example.test") && netplay::Set(r.share,"games") && netplay::Set(r.path,"/Example/game.xci"));
 u8 h[32];sha256CalculateHash(h,&r,sizeof(r));auto key=netplay::Hex(h);
 auto name=std::string(netplay::Directory)+"/"+key+".link";auto f=std::fopen(name.c_str(),"wb");
 assert(f && std::fwrite(&r,sizeof(r),1,f)==1 && !std::fclose(f));return std::string(netplay::Prefix)+key+".xci";
}
int main(){
 std::filesystem::create_directories(netplay::Directory);
 live={{{129,app+2048},5},{{130,app+4097},5},{{128,app},5}};
 auto expect=[](int fallback,int want){assert(!ResolveHomeBadge(app,fallback) && fallback==want);};
 usb_package="/Games/Example/base.nsp";expect(1,4);usb_package.clear();expect(1,1);
 for(bool nfs:{false,true}){
  usb_package=route(nfs);expect(-1,nfs?8:6);
  assert(nexus_sdnet::Make(sd_member,usb_package.c_str(),&program,16384,0,16384));
  native_size=nexus_sdnet::FileBytes;connected=false;expect(-1,nfs?7:5);
  auto key=netplay::Hex(sd_member.route);auto path=std::string(netplay::Directory)+"/"+key+".link";
  auto f=std::fopen(path.c_str(),"rb+");assert(f && !std::fseek(f,128,SEEK_SET) && std::fputc(1,f)!=EOF && !std::fclose(f));
  int previous=-1;assert(ResolveHomeBadge(app,previous)!=0 && previous==-1);
  connected=true;native_size=0;
 }
 usb_rc=MAKERESULT(140,205);expect(1,0);usb_rc=0;
 connected=false;expect(1,-1);native_size=0x100000;expect(-1,0);
 live={{{128,app},4}};expect(1,0);
 live.clear();expect(1,0);
 caps=0;expect(1,1);query_rc=55;int state=1;assert(ResolveHomeBadge(app,state)==55);
}
