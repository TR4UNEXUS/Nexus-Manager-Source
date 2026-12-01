// Local fault-injection harness; not shipped with release assets.
#include <algorithm>
#include <cassert>
#include <climits>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <memory>
#include <string>
#include <utility>
#include <vector>
#include "nexus/network_rate.hpp"
#include "nexus/usb_verification_proof.hpp"
#include <openssl/sha.h>
using u8=std::uint8_t;using u32=std::uint32_t;using u64=std::uint64_t;using s64=std::int64_t;using Result=u32;
constexpr u64 MiB=1024*1024;
constexpr Result Cancelled=201,ReadFailure=202,HashFailure=203,VerifyFailure=204,ValidateFailure=205,PublishFailure=206;
constexpr Result Result_YatiInvalidNcaSha256=HashFailure;
constexpr unsigned NcmContentType_DeltaFragment=6;
#define R_FAILED(rc) ((rc)!=0)
#define R_SUCCEEDED(rc) ((rc)==0)
#define R_TRY(expression) do {const auto result=(expression);if(result)return result;}while(false)
#define R_UNLESS(expression,result) do {if(!(expression))return (result);}while(false)
#define R_SUCCEED() return 0
template<class F>struct ScopeExit {F callback;~ScopeExit(){callback();}};
#define JOIN_IMPL(a,b) a##b
#define JOIN(a,b) JOIN_IMPL(a,b)
#define ON_SCOPE_EXIT(...) ScopeExit JOIN(cleanup_,__COUNTER__){[&]{__VA_ARGS__;}}
namespace nexus {constexpr Result Invalid=299;void Log(const char*,Result,u64){}}
struct Sha256Context {SHA256_CTX ctx;};
void sha256ContextCreate(Sha256Context* h){SHA256_Init(&h->ctx);}
void sha256ContextUpdate(Sha256Context* h,const void* p,size_t n){SHA256_Update(&h->ctx,p,n);}
void sha256ContextGetHash(Sha256Context* h,void* out){auto copy=h->ctx;SHA256_Final(static_cast<u8*>(out),&copy);}
void sha256CalculateHash(void* out,const void* p,size_t n){SHA256(static_cast<const u8*>(p),n,static_cast<u8*>(out));}
u64 now{};u64 armGetSystemTick(){return now;}u64 armTicksToNs(u64 tick){return tick;}
struct Event {std::string kind,stage,note;s64 done{},total{};unsigned id{};};
static std::vector<Event> events;
static unsigned read_calls{},validate_calls{},cancel_at{},read_fail_at{},validate_fail_at{},hash_fail_id{},verify_fail_id{},publish_fail_id{};
static bool cancel_now{};
static std::vector<unsigned> published,verified;
static std::vector<bool> published_reused;
struct Clock {void Update(){}};
struct Safety {void Touch(u64){}};
struct ProgressBox {
    s64 m_size{},m_offset{},m_last_offset{},m_speed{};bool m_detailed{},m_overall{},m_finishing{};
    std::string m_transfer,m_progress_note,m_byte_detail;
    Clock m_timestamp;Safety m_safety;nexus::network::RateMeter m_network_rate;
    Result ShouldExitResult(){return cancel_now||(cancel_at&&read_calls>=cancel_at)?Cancelled:0;}
    // PROGRESS_DECLARATIONS
};
struct RecordOnExit {ProgressBox* box;const char* method;~RecordOnExit(){events.push_back({method,box->m_transfer,box->m_progress_note,box->m_offset,box->m_size});}};
#define SCOPED_MUTEX(p) RecordOnExit record{this,__func__}
// PROGRESS_METHODS
struct NcmContentId {u8 bytes[16]{};};
namespace nca {
struct Header {u64 size{};};
struct ContentHash {
    unsigned id{};u64 bytes{};
    void EnablePlaintextOrigin(){}
    void Update(const void* buffer,u64 count,const void*){const auto current=*static_cast<const u8*>(buffer);assert(!id||id==current);id=current;bytes+=count;}
    bool Matches(const void* expected,unsigned count){assert(count==16||count==32);assert(*static_cast<const u8*>(expected)==id);events.push_back({"hash","","",s64(bytes),s64(bytes),id});return id!=hash_fail_id;}
};
}
struct NcaCollection {
    nca::Header header{};u8 type{};NcmContentId content_id{};std::string name;
    u8 expected_hash[32]{};u64 expected_size{};bool has_expected_hash{},verified_alias{},skipped{};
    nexus::verification::Written usb_written;
};
// VERIFICATION_KEY
struct CnmtCollection:NcaCollection {std::vector<NcaCollection> ncas;};
struct Destination {
    bool usb{true};bool IsUsb()const{return usb;}
    Result Validate(){return ++validate_calls==validate_fail_at?ValidateFailure:0;}
    Result Verify(int,const NcmContentId& id,u64 size){events.push_back({"verify","","",s64(size),s64(size),id.bytes[0]});if(id.bytes[0]==verify_fail_id)return VerifyFailure;verified.push_back(id.bytes[0]);return 0;}
};
namespace nexusapp {
Result ReadContent(int,int,const NcmContentId& id,u64,u64 offset,void* data,u64 count){
    events.push_back({"read","","",s64(offset),s64(count),id.bytes[0]});
    if(++read_calls==read_fail_at)return ReadFailure;
    std::memset(data,id.bytes[0],count);return 0;
}
}
template<class... Args>void log_write(const char*,Args...){}
// VERIFICATION_STATE
struct Yati {
    ProgressBox* pbox;Destination* destination;UsbVerificationProgress* usb_verification{};
    bool quick_usb_final_verify{};nexus::verification::Cache usb_verified{};
    int physical_target{},cs{};u64 usb_generation{1};struct {u8 header_key[32]{};}keys{};
    Result PublishNcas(const CnmtCollection&);
    Result VerifyReusedNca(const NcaCollection&,bool allow_written=false,const u8* exact_output_hash=nullptr,Result exact_hash_error=Result_YatiInvalidNcaSha256);
    Result PublishNca(const NcaCollection& nca){
        published.push_back(nca.content_id.bytes[0]);published_reused.push_back(nca.skipped);
        if(nca.content_id.bytes[0]==publish_fail_id)return PublishFailure;
        return destination->IsUsb()?VerifyReusedNca(nca):0;
    }
};
// YATI_METHODS

NcaCollection File(unsigned id,u64 size,bool reuse=false){
    NcaCollection nca;nca.header.size=nca.expected_size=size;nca.has_expected_hash=true;
    nca.content_id.bytes[0]=nca.expected_hash[0]=id;nca.skipped=reuse;nca.name="content"+std::to_string(id)+".nca";return nca;
}
CnmtCollection Bundle(){
    CnmtCollection result;static_cast<NcaCollection&>(result)=File(1,MiB,true);
    result.ncas={File(2,2*MiB,false),File(3,7*MiB,true),File(4,12*MiB,false)};
    result.ncas.back().type=NcmContentType_DeltaFragment;return result;
}
void Reset(){
    events.clear();published.clear();published_reused.clear();verified.clear();
    read_calls=validate_calls=cancel_at=read_fail_at=validate_fail_at=hash_fail_id=verify_fail_id=publish_fail_id=0;
    cancel_now=false;
}
std::vector<Event> Updates(){std::vector<Event> result;for(const auto& event:events)if(event.kind=="UpdateTransfer")result.push_back(event);return result;}
void Monotonic(u64 total,bool complete){
    s64 previous=-1;unsigned completions{};for(const auto& event:Updates()){
        assert(event.total==s64(total)&&event.done>=previous&&event.done>=0&&event.done<=event.total);previous=event.done;
        if(event.done==event.total)++completions;
    }
    assert(completions==(complete?1:0));
}
void Clean(const Yati& yati,const ProgressBox& box){assert(!yati.usb_verification&&box.m_progress_note.empty());}
int main(){
    ProgressBox box;Destination destination;Yati yati{&box,&destination};
    const auto bundle=Bundle();
    Reset();box.BeginNetworkTransfer();box.AddNetworkBytes(8*MiB);now=500'000'000;
    auto nas=box.m_network_rate.Sample(now);assert(nas.active&&nas.received==8*MiB&&nas.bytes_per_second>0);
    events.clear();
    assert(!yati.PublishNcas(bundle));Clean(yati,box);Monotonic(10*MiB,true);
    assert((published==std::vector<unsigned>{1,2,3}));
    assert((published_reused==std::vector<bool>{true,false,true}));
    assert((verified==std::vector<unsigned>{1,2,3}));
    assert(std::count_if(events.begin(),events.end(),[](const auto& e){return e.kind=="NewTransfer";})==1);
    bool first=false,second=false;size_t final_verify{},final_progress{};
    for(size_t i=0;i<events.size();++i){const auto& event=events[i];
        if(event.kind=="UpdateTransfer"){
            assert(event.stage=="Verifying USB content");
            first|=event.done==s64(MiB)&&event.note=="Verified 1 of 3 files";
            second|=event.done==s64(3*MiB)&&event.note=="Verified 2 of 3 files";
            if(event.done==event.total)final_progress=i;
        }
        if(event.kind=="verify"&&event.id==3)final_verify=i;
    }
    assert(first&&second&&final_progress>final_verify);
    now=1'000'000'000;nas=box.m_network_rate.Sample(now);
    assert(nas.active&&nas.received==8*MiB&&nas.bytes_per_second==0);
    box.AddNetworkBytes(MiB);now=1'500'000'000;nas=box.m_network_rate.Sample(now);
    assert(nas.active&&nas.received==9*MiB&&nas.bytes_per_second>0);

    // Same ProgressBox/Yati can start another title's independent batch.
    Reset();CnmtCollection second_batch;static_cast<NcaCollection&>(second_batch)=File(5,3*MiB);
    second_batch.ncas.push_back(File(6,MiB,true));assert(!yati.PublishNcas(second_batch));
    Clean(yati,box);Monotonic(4*MiB,true);
    assert(Updates().front().done==0&&Updates().front().total==s64(4*MiB));
    assert(std::count_if(events.begin(),events.end(),[](const auto& e){return e.kind=="NewTransfer";})==1);

    // A tiny last file must not cause a premature 100% or a backwards update.
    Reset();CnmtCollection tiny;static_cast<NcaCollection&>(tiny)=File(7,10*MiB);
    tiny.ncas.push_back(File(8,1,true));assert(!yati.PublishNcas(tiny));Clean(yati,box);Monotonic(10*MiB+1,true);
    const auto tiny_updates=Updates();assert(tiny_updates[tiny_updates.size()-2].done<=s64(10*MiB+1-(10*MiB+1)/1000));
    assert(std::count_if(events.begin(),events.end(),[](const auto& e){return e.kind=="verify";})==2);

    // Cancel/read/hash/physical verify/publication faults retain partial progress
    // and release the scope so a retry can start cleanly on this same object.
    for(unsigned failure=0;failure<8;++failure){
        Reset();Result expected{};
        switch(failure){
            case 0:cancel_at=4;expected=Cancelled;break;
            case 1:cancel_at=10;expected=Cancelled;break; // after final hash, before physical registration
            case 2:read_fail_at=4;expected=ReadFailure;break;
            case 3:hash_fail_id=2;expected=HashFailure;break; // newly copied file
            case 4:hash_fail_id=3;expected=HashFailure;break; // reused final file
            case 5:verify_fail_id=3;expected=VerifyFailure;break;
            case 6:publish_fail_id=2;expected=PublishFailure;break;
            default:validate_fail_at=4;expected=ValidateFailure;break;
        }
        assert(yati.PublishNcas(bundle)==expected);Clean(yati,box);Monotonic(10*MiB,false);
        assert(std::count_if(events.begin(),events.end(),[](const auto& e){return e.kind=="NewTransfer";})==1);
        Reset();assert(!yati.PublishNcas(second_batch));Clean(yati,box);Monotonic(4*MiB,true);
    }

    // Planning uses uncompressed expected sizes, validates every size, and
    // rejects signed-counter overflow before any storage read/publication.
    for(unsigned invalid=0;invalid<5;++invalid){
        Reset();auto malformed=bundle;
        if(invalid==0)malformed.header.size=malformed.expected_size=0;
        if(invalid==1)malformed.expected_size=malformed.header.size+1;
        if(invalid==2)malformed.header.size=malformed.expected_size=u64(INT64_MAX)+1;
        if(invalid==3)malformed.header.size=malformed.expected_size=INT64_MAX;
        if(invalid==4)malformed.ncas[0].header.size=malformed.ncas[0].expected_size=INT64_MAX;
        assert(yati.PublishNcas(malformed)==nexus::Invalid);
        assert(!read_calls&&published.empty()&&events.empty()&&!yati.usb_verification);
    }
    Reset();CnmtCollection largest;static_cast<NcaCollection&>(largest)=File(9,INT64_MAX);
    cancel_now=true;assert(yati.PublishNcas(largest)==Cancelled);assert(!read_calls);Clean(yati,box);Monotonic(INT64_MAX,false);
    Reset();auto ignored=bundle;ignored.ncas.back().header.size=0;ignored.ncas.back().expected_size=UINT64_MAX;
    assert(!yati.PublishNcas(ignored));Clean(yati,box);Monotonic(10*MiB,true);

    // Explicitly reject nested aggregation without clearing the outer scope.
    Reset();UsbVerificationProgress outer{1,0,1,0};yati.usb_verification=&outer;
    assert(yati.PublishNcas(bundle)==nexus::Invalid&&yati.usb_verification==&outer&&events.empty());yati.usb_verification=nullptr;

    // Local standalone reuse checks still get their own honest phase/bar.
    for(bool failure:{false,true}){
        Reset();auto file=File(10,2*MiB,true);file.has_expected_hash=false;file.verified_alias=true;
        if(failure)verify_fail_id=10;
        assert(yati.VerifyReusedNca(file)==(failure?VerifyFailure:0));Monotonic(2*MiB,!failure);
        assert(!yati.usb_verification&&box.m_transfer=="Checking USB file");
        assert(std::count_if(events.begin(),events.end(),[](const auto& e){return e.kind=="NewTransfer";})==1);
    }
    Reset();destination.usb=false;box.m_progress_note="Existing SD progress";
    assert(!yati.PublishNcas(bundle));assert(events.empty()&&!read_calls&&!yati.usb_verification);
    assert(box.m_progress_note=="Existing SD progress"&&(published==std::vector<unsigned>{1,2,3}));
    std::cout<<"Actual Yati aggregate verification + ProgressBox setters: unequal/new/reused files, delta exclusion, one reset, final-check gating, tiny last file, errors/cancel, overflow, retry, standalone/SD and independent NAS telemetry passed\n";
}
