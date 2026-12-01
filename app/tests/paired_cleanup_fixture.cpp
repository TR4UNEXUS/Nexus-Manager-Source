#include "nexus/wifi_link.hpp"
#include "nexus/paired_removal.hpp"
#include <algorithm>
#include <array>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>
using u8=uint8_t; using u64=uint64_t; using Result=unsigned;
#define R_UNLESS(x,e) do{if(!(x))return e;}while(false)
#define R_TRY(x) do{Result r=(x);if(r)return r;}while(false)
#define R_FAILED(x) ((x)!=0)
#define R_SUCCEEDED(x) ((x)==0)
namespace sphaira::ui {struct ProgressBox{Result ShouldExitResult(){return 0;}};}
namespace nexus {constexpr Result Invalid=1,Unavailable=2;
enum class Target{Sd,Usb,Internal};
namespace directupload {
struct Link {std::string folder;u64 family{},generation{};bool mod{},remove_mod{},paste{},remove_file{},cleanup_scan{},cleanup_apply{};};
sphaira::nexusapp::exchange::PairedRemoval<Link> links;
}}
namespace sphaira::nexusapp {
using namespace nexus;
enum class CleanupKind{Content,Ticket};
struct CleanupItem {CleanupKind kind;Target target;u64 application,generation,bytes;std::array<u8,16> content;std::string name,reason;};
struct CleanupScan{std::vector<CleanupItem> items;};
struct CleanupBatchPlan{size_t ready{};std::vector<CleanupItem> items;};
struct CleanupBatchReport{size_t removed{},skipped{},failed{};u64 bytes{};bool restart{};};
std::vector<CleanupItem> data; bool fail_usb=false; size_t applied{};
Result ScanUnlinkedContent(ui::ProgressBox*,Target target,CleanupScan& scan){
    if(fail_usb&&target==Target::Usb)return Unavailable;
    for(auto& i:data)if(i.target==target&&i.kind==CleanupKind::Content)scan.items.push_back(i);
    return 0;
}
Result ScanUnusedTickets(ui::ProgressBox*,CleanupScan& scan){for(auto& i:data)if(i.kind==CleanupKind::Ticket)scan.items.push_back(i);return 0;}
Result PreviewCleanupBatch(ui::ProgressBox*,const std::vector<CleanupItem>& items,CleanupBatchPlan& plan){plan.items=items;plan.ready=items.size();return 0;}
Result ApplyCleanupBatch(ui::ProgressBox*,const CleanupBatchPlan& plan,CleanupBatchReport& r){for(auto& i:plan.items){++r.removed;r.bytes+=i.bytes;++applied;}return 0;}
}
// PRODUCTION
int main(){
    using namespace nexus;using namespace sphaira::nexusapp;
    const std::string scan(32,'a'),apply(32,'b'), stale(32,'c');
    sphaira::ui::ProgressBox p;std::string sent,details;uint8_t mask=0;
    auto req=[&](std::string op,std::string path,u64 bytes=0){
        sent.clear();
        return pairedcleanup::Request(op,path,bytes,[&](void* b,size_t n){if(n!=1)return -1;std::memcpy(b,&mask,1);return 1;},
            [&](const void* b,size_t n){sent.append(static_cast<const char*>(b),n);return true;});
    };
    CleanupItem first{CleanupKind::Content,Target::Sd,0x0100000000023000ULL,0,1024,{1},"A\tname",""};
    auto second=first;second.content[0]=2;second.bytes=2048;auto ticket=first;ticket.kind=CleanupKind::Ticket;ticket.target=Target::Internal;ticket.bytes=0;
    data={first,second,ticket};fail_usb=true;
    assert(req("CLEANSCAN",scan)&&sent=="ACCEPTED\n");
    assert(directupload::links.Take()->cleanup_scan);
    assert(!pairedcleanup::Run(&p,scan,true,details));directupload::links.Finish("DONE");
    assert(req("CLEANLIST",scan)&&sent.find("A name")!=sent.npos&&sent.find("S\tUSB\t0x")!=sent.npos);
    assert(!req("CLEANAPPLY",apply+"|"+stale,1));
    mask=128;assert(!req("CLEANAPPLY",apply+"|"+scan,1));mask=0;assert(!req("CLEANAPPLY",apply+"|"+scan,1));
    mask=7;assert(req("CLEANAPPLY",apply+"|"+scan,1)&&sent=="READY\nACCEPTED\n");
    assert(!req("CLEANAPPLY",apply+"|"+scan,1)&&!applied);
    data[1].bytes++;assert(directupload::links.Take()->cleanup_apply);
    assert(!pairedcleanup::Run(&p,apply,false,details));directupload::links.Finish("DONE");
    assert(applied==2&&req("CLEANRESULT",apply)&&sent.find("Removed 2 of 3")!=sent.npos&&sent.find("1024 confirmed bytes")!=sent.npos);
    assert(!req("CLEANLIST",scan));pairedcleanup::Reset();assert(!req("CLEANRESULT",apply));
    puts("Paired scan, partial inventory, signed-in session selection, stale proof, replay rejection and confirmed results passed.");
}

