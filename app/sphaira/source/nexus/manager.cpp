#include "nexus/problem_reports.hpp"
#include "nexus/localize.hpp"
#include "nexus/usb_readiness.hpp"
#include "nexus/copy_publication.hpp"
#include "nexus/diagnostics.hpp"
#include "nexus/routing_backup.hpp"
#include "nexus/index_recovery.hpp"
// SPDX-License-Identifier: GPL-3.0-or-later
#include "nexus/manager.hpp"
#include "nexus/game_cleanup.hpp"
#include "nexus/content_compat_core.hpp"
#include "yati/container/nsp.hpp"
#include "yati/container/xci.hpp"
#include "nexus/package.hpp"
#include "nexus/linked_game_folder.hpp"
#include "nexus/package_playback.hpp"
#include "nexus/safety.hpp"
#include "nexus/homebrew.hpp"
#include "nexus/library.hpp"
#include "nexus/port_catalog.hpp"
#include "nexus/home_badges.hpp"
#include "nexus/completion.hpp"
#include "nexus/dump.hpp"
#include "nexus/overall_transfer.hpp"
#include "nexus/installed_move_core.hpp"
#include "nexus/startup_trace.hpp"
#include "yati/nx/nca.hpp"
#include "yati/nx/crypto.hpp"
#include "yati/yati.hpp"
#include "yati/nx/ncm.hpp"
#include "yati/nx/ns.hpp"
#include "title_info.hpp"
#include "defines.hpp"
#include <algorithm>
#include <cstring>
#include <map>
#include <set>
#include <cstdio>

namespace sphaira::nexusapp {
namespace {
constexpr Result Invalid = nexus::Invalid;
struct CopyTimer {
    u64& elapsed;
    u64 start{armGetSystemTick()};
    ~CopyTimer(){elapsed+=armTicksToNs(armGetSystemTick()-start)/1000;}
};
struct Storage {
    NcmContentStorage cs{};
    NcmContentMetaDatabase db{};
    u64 generation{};
    Target target{};
    ~Storage() { ncmContentMetaDatabaseClose(&db); ncmContentStorageClose(&cs); }
    Result Open(Target t, bool database = true) {
        target=t;
        R_TRY(OpenStorage(t,cs,&generation));
        if(database) R_TRY(ncmOpenContentMetaDatabase(&db,nexus::LogicalStorage(t)));
        R_SUCCEED();
    }
};
Result CheckStorage(Storage& s) {
    if(s.target==Target::Usb){nexus::Client c;return c.Check(s.generation);}
    R_SUCCEED();
}
std::string UsbContentPath(const NcmContentId& id) {
    // C21 Host and pinned USB storage both use the Fat16K NCM path scheme:
    // SHA256 of the 16 raw ID bytes, first digest byte as an 8-digit directory.
    // Do not use GetPath here: its Horizon-facing availability check may reject
    // an uncopied/unregistered destination or resolve a different SD duplicate.
    static_assert(sizeof(id)==16);
    u8 hash[32];sha256CalculateHash(hash,&id,sizeof(id));
    char path[64]{};
    snprintf(path,sizeof(path),"/registered/%08X/%s.nca",static_cast<unsigned>(hash[0]),HexId(&id).c_str());
    return path;
}
Result InspectContent(Storage& s,const NcmContentInfo& info,bool& present) {
    present=false;u64 expected{};ncmContentInfoSizeToU64(&info,&expected);
    R_TRY(CheckStorage(s));
    if(s.target==Target::Usb) {
        // Routed Has/GetSize may describe an SD duplicate; inspect USB itself.
        nexus::Client c;nexus::Info physical{};
        R_TRY(c.Check(s.generation));
        const auto path=UsbContentPath(info.content_id);
        const auto rc=c.Stat(s.generation,path,physical);
        if(rc==MAKERESULT(140,205))R_SUCCEED(); // owner's FileNotFound, not any I/O error
        R_TRY(rc);
        R_UNLESS(!physical.directory && physical.size==expected,Invalid);
        present=true;
    } else {
        R_TRY(ncmContentStorageHas(&s.cs,&present,&info.content_id));
        if(present){
            s64 size{};R_TRY(ncmContentStorageGetSizeFromContentId(&s.cs,&size,&info.content_id));
            R_UNLESS(size>=0 && static_cast<u64>(size)==expected,Invalid);
        }
    }
    R_SUCCEED();
}
struct Meta { NcmContentMetaKey key{}; std::vector<u8> raw; std::vector<NcmContentInfo> infos; };
// Stack-owned only. Not a saved receipt or a capability accepted from callers.
// Keep the exact physical source/destination sessions open through removal.
struct TransferSession {
    Storage source,destination;
    std::vector<Meta> verified_metas;
    u64 application{},verified_bytes{};
    bool ready{},resuming{};
    std::map<std::string,std::array<u8,32>> hashes;
    TransferSession()=default;
    TransferSession(const TransferSession&)=delete;
    TransferSession& operator=(const TransferSession&)=delete;
};
bool SameVerifiedMeta(const Meta& current,const Meta& checked) {
    if(!nexus::SameMetaKey(current.key,checked.key) || current.raw!=checked.raw || current.infos.size()!=checked.infos.size())return false;
    // Content infos are fetched separately from raw metadata. Bind the exact
    // IDs and sizes verified, even if metadata changed between those calls.
    for(size_t index=0;index<current.infos.size();++index){
        const auto& a=current.infos[index];const auto& b=checked.infos[index];
        u64 a_size{},b_size{};ncmContentInfoSizeToU64(&a,&a_size);ncmContentInfoSizeToU64(&b,&b_size);
        if(a_size!=b_size || a.content_type!=b.content_type || std::memcmp(&a.content_id,&b.content_id,sizeof(a.content_id)))return false;
    }
    return true;
}
struct TransferProgress {
    ui::ProgressBox* box;
    nexus::safety::OverallTransfer work;
    std::string label;
    bool finishing{};
    explicit TransferProgress(ui::ProgressBox* p):box(p){}
    void Show(){box->SetOverallTransfer(work.Offset(),work.Total(),label,finishing);}
    bool Begin(u64 bytes){if(!work.Begin(bytes))return false;label="Preparing files"_nx;Show();return true;}
    void Pass(const std::string& name){label=name;Show();}
    bool Advance(u64 bytes){if(!work.Advance(bytes))return false;box->AddTransferBytes(bytes);Show();return true;}
    void Finish(unsigned percent,const std::string& name){
        if(work.Finish(percent)){finishing=true;label=name;Show();}
    }
};
Result LoadMeta(NcmContentMetaDatabase& db, const NcmContentMetaKey& key, Meta& m,bool legacy_scan=false) {
    m.key = key;
    u64 size{}, actual{};
    R_TRY(ncmContentMetaDatabaseGetSize(&db,&size,&key));
    R_UNLESS(size >= sizeof(NcmContentMetaHeader) && size <= 32*1024*1024,Invalid);
    m.raw.resize(size);
    R_TRY(ncmContentMetaDatabaseGet(&db,&key,&actual,m.raw.data(),size));
    R_UNLESS(size == actual,Invalid);
    R_TRY(ncm::GetContentInfos(&db,&key,m.infos));
    const auto* header = reinterpret_cast<const NcmContentMetaHeader*>(m.raw.data());
    R_UNLESS(m.infos.size() == header->content_count,Invalid);
    const u64 minimum=sizeof(*header)+header->extended_header_size+static_cast<u64>(header->content_count)*sizeof(NcmContentInfo)+static_cast<u64>(header->content_meta_count)*sizeof(NcmContentMetaInfo);
    // Older homebrew forwarder generators declared a nonexistent meta reference.
    // Read-only library recognition may inspect this exact layout. Move/delete
    // verification remains strict; no stored metadata is rewritten by the scan.
    const bool legacy=legacy_scan && key.type==NcmContentMetaType_Application &&
        header->content_count==3 && header->content_meta_count==1 &&
        header->extended_header_size==sizeof(NcmApplicationMetaExtendedHeader) &&
        minimum==m.raw.size()+sizeof(NcmContentMetaInfo);
    R_UNLESS(minimum<=m.raw.size() || legacy,Invalid);
    R_SUCCEED();
}
struct SharedReferenceReader {
    static_assert(sizeof(NcmContentMetaHeader)==nexus::installed_move::HeaderSize);
    static_assert(offsetof(NcmContentMetaHeader,extended_header_size)==0);
    static_assert(offsetof(NcmContentMetaHeader,content_count)==2);
    static_assert(sizeof(NcmContentInfo)==0x18);
    ui::ProgressBox* progress;
    Storage& storage;
    const NcmContentMetaKey& key;
    Result Check() { R_TRY(progress->ShouldExitResult());return CheckStorage(storage); }
    Result Size(u64& size) { return ncmContentMetaDatabaseGetSize(&storage.db,&size,&key); }
    Result Header(std::array<u8,nexus::installed_move::HeaderSize>& header,u64& actual) {
        return ncmContentMetaDatabaseGet(&storage.db,&key,&actual,header.data(),header.size());
    }
    Result Infos(s32 offset,NcmContentInfo* infos,size_t capacity,s32& count) {
        return ncmContentMetaDatabaseListContentInfo(&storage.db,&count,infos,capacity,&key,offset);
    }
};
bool ForwarderAddressSpace(Storage& s,const NcmContentInfo& info,const keys::Keys& keys,const nca::Header& header,unsigned& address){
    for(size_t i=0;i<4;++i){
        const auto& fs=header.fs_header[i];const auto& section=header.fs_table[i];
        if(!fs.IsValid()||fs.fs_type!=nca::FileSystemType_PFS0||fs.hash_type!=nca::HashType_HierarchicalSha256||
            section.GetOffsetEnd()<=section.GetOffset()||section.GetOffsetEnd()>header.size)continue;
        const auto& layer=fs.hash_data.hierarchical_sha256_data.pfs0_layer;
        if(!nexus::library::Range(layer.offset,layer.size,section.GetSize())||layer.size<16)continue;
        auto read=[&](u64 offset,size_t size,std::vector<u8>& out)->bool{
            if(size>65536||!nexus::library::Range(offset,size,layer.size))return false;
            const auto absolute=section.GetOffset()+layer.offset+offset,aligned=absolute&~u64{15};const auto pad=absolute-aligned;
            out.resize(size+pad);if(R_FAILED(ReadContent(s.target,s.cs,info.content_id,s.generation,aligned,out.data(),out.size())))return false;
            if(fs.encryption_type==nca::EncryptionType_AesCtr){
                const FsRightsId empty{};if(std::memcmp(&header.rights_id,&empty,sizeof(empty))||header.kaek_index>=3||header.GetKeyGeneration()>0x20)return false;
                auto h=header;if(R_FAILED(nca::DecryptKeak(keys,h)))return false;
                u8 ctr[16]{};crypto::SetCtr(ctr,fs.section_ctr,aligned);Aes128CtrContext ctx;aes128CtrContextCreate(&ctx,h.key_area[2].area,ctr);
                aes128CtrCrypt(&ctx,out.data(),out.data(),out.size());
            }else if(fs.encryption_type!=nca::EncryptionType_None)return false;
            out.erase(out.begin(),out.begin()+pad);return true;
        };
        std::vector<u8> pfs;if(!read(0,16,pfs)||std::memcmp(pfs.data(),"PFS0",4))continue;
        const u64 bytes=16+u64(nexus::library::Read<u32>(pfs,4))*24+nexus::library::Read<u32>(pfs,8);
        if(bytes>65536||!read(0,bytes,pfs))continue;
        u64 offset{},size{};if(!nexus::library::PfsFile(pfs,layer.size,"main.npdm",offset,size)||size<16)continue;
        std::vector<u8> npdm;if(!read(offset,16,npdm)||std::memcmp(npdm.data(),"META",4))continue;
        address=(npdm[12]>>1)&7;return address==1||address==3;
    }
    return false;
}
std::string DetectForwarder(Storage& s,const NcmContentInfo& info,const keys::Keys& keys,Game& game){
    u64 size{};ncmContentInfoSizeToU64(&info,&size);
    if(info.content_type!=NcmContentType_Program || size<sizeof(nca::Header) || size>32*1024*1024)return {};
    nca::Header h{};if(R_FAILED(ReadContent(s.target,s.cs,info.content_id,s.generation,0,&h,sizeof(h))))return {};
    crypto::cryptoAes128Xts(&h,&h,keys.header_key,0,0x200,sizeof(h),false);
    if(!h.IsValid() || h.content_type!=nca::ContentType_Program || h.size!=size)return {};
    for(size_t i=0;i<4;++i){
        const auto& fs=h.fs_header[i];const auto& section=h.fs_table[i];
        const bool ctr=fs.encryption_type==nca::EncryptionType_AesCtr;
        if(!fs.IsValid() || fs.fs_type!=nca::FileSystemType_RomFS || (!ctr && fs.encryption_type!=nca::EncryptionType_None) ||
            fs.hash_type!=nca::HashType_HierarchicalIntegrity || section.GetOffsetEnd()<=section.GetOffset() || section.GetOffsetEnd()>size)continue;
        const auto& tree=fs.hash_data.integrity_meta_info.info_level_hash;
        if(tree.max_layers!=7)continue; // six stored levels, master is the seventh
        const auto& level=tree.levels[5];
        if(level.hash_data_size>64*1024 || !nexus::library::Range(level.logical_offset,level.hash_data_size,section.GetSize()))continue;
        std::vector<u8> data(level.hash_data_size);
        if(R_FAILED(ReadContent(s.target,s.cs,info.content_id,s.generation,section.GetOffset()+level.logical_offset,data.data(),data.size())))continue;
        if(ctr){
            const FsRightsId empty{};
            if(std::memcmp(&h.rights_id,&empty,sizeof(empty)) || h.kaek_index>=3 || h.GetKeyGeneration()>0x20 ||
                ((section.GetOffset()+level.logical_offset)&15))continue;
            // Small homebrew RomFS only; no ticket lookup or rights changes.
            auto copy=h;if(R_FAILED(nca::DecryptKeak(keys,copy)))continue;
            u8 counter[16]{};crypto::SetCtr(counter,fs.section_ctr,section.GetOffset()+level.logical_offset);
            Aes128CtrContext ctx;aes128CtrContextCreate(&ctx,copy.key_area[2].area,counter);
            aes128CtrCrypt(&ctx,data.data(),data.data(),data.size());
        }
        const auto path=nexus::library::ForwarderPath(data);if(!path.empty()){
            game.forwarder_usb_path=nexus::library::UsbForwarderPath(data);
            game.usb_forwarder=!game.forwarder_usb_path.empty();
            std::string checked,usb;bool path_found{},usb_found{};
            game.forwarder_migratable=nexus::library::RootText(data,"nextNroPath",checked,path_found) && path_found && checked==path &&
                nexus::library::RootText(data,"nexusUsbPath",usb,usb_found) && (!usb_found || game.usb_forwarder) &&
                nexus::library::ForwarderArguments(data,path,game.forwarder_args) &&
                ForwarderAddressSpace(s,info,keys,h,game.forwarder_address_space);
            return path;
        }
    }
    return {};
}
struct MoveSourceCheck {
    Storage& destination;
    CopyReport& report;
    ui::ProgressBox* progress;
};
Result AppMetas(u64 app, Storage& storage, std::vector<Meta>& metas, MoveSourceCheck* move_check=nullptr) {
    std::vector<ncm::ContentStorageRecord> records;
    R_TRY(ns::GetApplicationRecords(app,records));
    for(const auto& r:records) {
        bool has_meta{};
        R_TRY(ncmContentMetaDatabaseHas(&storage.db,&has_meta,&r.key));
        if(!has_meta)continue;
        nexus::Log("source-record-type",0,r.key.type);
        R_UNLESS(r.key.type >= NcmContentMetaType_Application && r.key.type <= NcmContentMetaType_DataPatch,nexus::registration::SourceRecordUnsupported);
        Meta m;
        R_TRY(LoadMeta(storage.db,r.key,m));
        // A move includes every base/update/DLC record in this source storage.
        // Partial physical copies are not silently treated as complete games.
        size_t present{};
        std::vector<const NcmContentInfo*> missing;
        for(const auto& info:m.infos) {
            bool has{};R_TRY(InspectContent(storage,info,has));
            if(has)++present;
            else if(move_check)missing.push_back(&info);
        }
        if(!present)continue;
        nexus::Log("source-record-present",0,present);nexus::Log("source-record-expected",0,m.infos.size());
        if(present!=m.infos.size()){
            if(move_check){
                // The destination is already open. Only inspect the files missing
                // from this record; a split installation is never authorized to move.
                size_t found{},checked{};
                for(const auto* info:missing){
                    if(move_check->progress)R_TRY(move_check->progress->ShouldExitResult());
                    bool has{};
                    const auto rc=InspectContent(move_check->destination,*info,has);
                    if(R_FAILED(rc)){nexus::Log("move-other-location-query",rc);break;}
                    ++checked;
                    if(has)++found;
                }
                nexus::Log("move-missing-found-on-destination",0,found);
                nexus::Log("move-missing-checked-on-destination",0,checked);
                move_check->report.DescribePartial(nexus::TargetName(storage.target),nexus::TargetName(move_check->destination.target),
                    present,m.infos.size(),found,checked);
            }
            return nexus::registration::SourceIncomplete;
        }
        metas.push_back(std::move(m));
    }
    R_UNLESS(!metas.empty(),nexus::registration::SourceNotFound);
    R_SUCCEED();
}
Result HashContent(ui::ProgressBox* p, Target t, Storage& s, const NcmContentInfo& i, std::array<u8,32>& hash, CopyReport* report=nullptr,TransferProgress* progress=nullptr) {
    u64 size{}; ncmContentInfoSizeToU64(&i,&size);
    Sha256Context ctx; sha256ContextCreate(&ctx);
    std::vector<u8> buf(4*1024*1024);
    // One session/path per full-file pass, not a service open/close every 4 MiB.
    // C21 ReadFileAtGeneration checks the same generation under its volume lock
    // on EVERY read request, including Client::Read's bounded subrequests.
    nexus::Client usb;std::string path;
    if(t==Target::Usb){R_TRY(usb.Check(s.generation));path=UsbContentPath(i.content_id);}
    for(u64 off=0;off<size;) {
        if(report){report->offset=off;report->size=size;}
        R_TRY(p->ShouldExitResult());
        const auto count = std::min<u64>(buf.size(),size-off);
        if(t==Target::Usb){
            u64 actual{};R_TRY(usb.Read(s.generation,path,off,buf.data(),count,actual));
            R_UNLESS(actual==count,Invalid);
        }else{R_TRY(ReadContent(t,s.cs,i.content_id,s.generation,off,buf.data(),count));}
        sha256ContextUpdate(&ctx,buf.data(),count);
        off += count;
        if(progress){R_UNLESS(progress->Advance(count),Invalid);}else p->UpdateTransfer(off,size);
    }
    sha256ContextGetHash(&ctx,hash.data());
    R_SUCCEED();
}
Result VerifyCopied(ui::ProgressBox* p,Storage& dst,const NcmContentInfo& i,const std::array<u8,32>& copied_hash,CopyReport& report,TransferProgress* progress=nullptr) {
    // The digest is from the exact bytes successfully read/written in this copy,
    // never a receipt, content-ID prefix or a hash trusted from an earlier run.
    std::array<u8,32> actual{};
    const auto label=std::string("Checking the copy on "_nx)+nexus::TargetName(dst.target);
    if(progress)progress->Pass(label);else p->NewTransfer(label);
    report.At("Reading the destination for verification"_nx,"move-hash-destination");
    R_TRY(HashContent(p,dst.target,dst,i,actual,&report,progress));
    report.At("Comparing the copied bytes and destination"_nx,"move-compare-hashes");
    R_UNLESS(copied_hash==actual,Invalid);
    R_SUCCEED();
}
Result VerifyPair(ui::ProgressBox* p, Target source, Storage& src, Storage& dst, const NcmContentInfo& i, CopyReport* report=nullptr,TransferProgress* progress=nullptr,std::array<u8,32>* digest=nullptr) {
    std::array<u8,32> a{},b{};
    const auto original=std::string("Checking existing files on "_nx)+nexus::TargetName(source);
    if(progress)progress->Pass(original);else p->NewTransfer(original);
    if(report)report->At("Reading the original for verification"_nx,"move-hash-source");
    R_TRY(HashContent(p,source,src,i,a,report,progress));
    const auto copy=std::string("Checking existing files on "_nx)+nexus::TargetName(dst.target);
    if(progress)progress->Pass(copy);else p->NewTransfer(copy);
    if(report)report->At("Reading the destination for verification"_nx,"move-hash-destination");
    R_TRY(HashContent(p,dst.target,dst,i,b,report,progress));
    if(report)report->At("Comparing the original and copied file"_nx,"move-compare-hashes");
    R_UNLESS(a == b,Invalid);
    if(digest)*digest=a;
    R_SUCCEED();
}
class UsbSource final : public yati::source::Base {
    nexus::Client own_client;
    nexus::Client& client;
    u64 generation{}, size{};
    std::string path;
public:
    UsbSource(u64 gen,const std::string& p,nexus::Client* shared=nullptr):client(shared?*shared:own_client),generation(gen),path(p) {
        m_open_result = client.Check(gen);
        nexus::Info info{};
        if(R_SUCCEEDED(m_open_result)) m_open_result = client.Stat(gen,p,info);
        if(R_SUCCEEDED(m_open_result) && info.directory) m_open_result = Invalid;
        size=info.size;
    }
    u64 Size() const { return size; }
    Result Read(void* buf,s64 off,s64 length,u64* actual) override {
        *actual=0;
        R_UNLESS(off>=0 && length>=0 && static_cast<u64>(off)<=size,Invalid);
        return client.Read(generation,path,off,buf,std::min<u64>(length,size-off),*actual);
    }
};
}

Result InspectRemovalPackage(u64 gen,const std::string& path,ReviewedPackage& package,std::set<std::array<u8,16>>& ids){
    ids.clear();package={};
    UsbSource source(gen,path);R_TRY(source.GetOpenResult());
    R_UNLESS(source.Size()&&source.Size()<=INT64_MAX,nexus::Invalid);
    const auto kind=nexus::package::Classify(path);
    std::unique_ptr<yati::container::Base> container;
    if(kind==nexus::package::Kind::Nsp)container=std::make_unique<yati::container::Nsp>(&source,source.Size());
    else if(kind==nexus::package::Kind::Xci)container=std::make_unique<yati::container::Xci>(&source,source.Size());
    else return nexus::Invalid;
    yati::container::Collections members;R_TRY(container->GetCollections(members));
    R_UNLESS(!members.empty()&&members.size()<=65536,nexus::Invalid);
    Sha256Context hash;sha256ContextCreate(&hash);
    bool meta=false;
    for(const auto& m:members){
        R_UNLESS(m.offset>=0&&m.size>=0&&u64(m.offset)<=source.Size()&&u64(m.size)<=source.Size()-u64(m.offset),nexus::Invalid);
        sha256ContextUpdate(&hash,m.name.c_str(),m.name.size()+1);sha256ContextUpdate(&hash,&m.offset,sizeof(m.offset));sha256ContextUpdate(&hash,&m.size,sizeof(m.size));
        std::array<u8,16> id{};
        if(nexus::compat::ContentName(m.name,id.data(),false)){
            R_UNLESS(ids.insert(id).second&&m.size>=0xc00,nexus::Invalid);meta|=m.name.ends_with(".cnmt.nca");
            u64 got{};std::array<u8,0xc00> header{};R_TRY(source.Read(header.data(),m.offset,header.size(),&got));
            R_UNLESS(got==header.size(),nexus::Invalid);sha256ContextUpdate(&hash,header.data(),header.size());
        }else if(!m.name.ends_with(".tik")&&!m.name.ends_with(".cert")&&!m.name.ends_with(".xml")&&!m.name.ends_with(".jpg"))return nexus::Invalid;
    }
    R_UNLESS(meta&&!ids.empty(),nexus::Invalid);
    package.path=path;package.size=source.Size();sha256ContextGetHash(&hash,package.directory_hash.data());return 0;
}

std::string HexId(const void* ptr,size_t size) {
    static constexpr char hex[]="0123456789abcdef";
    auto bytes=static_cast<const u8*>(ptr);
    std::string out; out.reserve(size*2);
    for(size_t i=0;i<size;++i) { out+=hex[bytes[i]>>4]; out+=hex[bytes[i]&15]; }
    return out;
}
Result OpenStorage(Target target,NcmContentStorage& cs,u64* generation) {
    cs={};
    R_UNLESS(nexus::ValidTarget(target),Invalid);
    if(generation) *generation=0;
    if(target==Target::Internal) return ncmOpenContentStorage(&cs,NcmStorageId_BuiltInUser);
    Result rc{};
    const auto provider=nexus::Detect(rc);
    if(provider==nexus::Provider::Unknown) return rc;
    if(target==Target::Sd) {
        if(provider==nexus::Provider::Absent) return ncmOpenContentStorage(&cs,NcmStorageId_SdCard);
        return serviceDispatch(ncmGetServiceSession(),65030,.out_num_objects=1,.out_objects=&cs.s);
    }
    nexus::Client client; nexus::Status status{};
    R_TRY(client.Query(status));
    R_UNLESS(status.Available(),nexus::Unavailable);
    if(generation) *generation=status.generation;
    return ncmOpenContentStorage(&cs,NcmStorageId_SdCard);
}
Result CollectDumpRecords(u64 app,Target source,u64 generation,std::vector<DumpRecord>& records) {
    records.clear();
    Storage storage;R_TRY(storage.Open(source));
    if(source==Target::Usb)R_UNLESS(storage.generation==generation,nexus::Unavailable);
    std::vector<Meta> metas;R_TRY(AppMetas(app,storage,metas));
    for(auto& m:metas){
        if(std::ranges::any_of(records,[&](const auto& r){return nexus::SameMetaKey(r.key,m.key);}))continue;
        R_UNLESS(records.size()<4096,Invalid);
        records.push_back({m.key,std::move(m.infos)});
    }
    return CheckStorage(storage);
}
Result ReadContent(Target t,NcmContentStorage& cs,const NcmContentId& id,u64 gen,u64 off,void* data,size_t size) {
    if(t!=Target::Usb) return ncmContentStorageReadContentIdFile(&cs,data,size,&id,off);
    nexus::Client c; R_TRY(c.Check(gen));
    const auto path=UsbContentPath(id);
    u64 actual{}; R_TRY(c.Read(gen,path,off,data,size,actual));
    R_UNLESS(actual==size,Invalid);
    R_SUCCEED();
}
Result ListFiles(bool usb,const std::string& path,std::vector<Item>& items,u64& generation) {
    items.clear();
    R_UNLESS(nexus::VolumePathValid(path),Invalid);
    if(usb) {
        nexus::Client c; nexus::Status status{};
        R_TRY(c.Query(status)); R_UNLESS(status.Available(),nexus::Unavailable);
        if(generation) R_UNLESS(generation==status.generation,nexus::Unavailable);
        generation=status.generation;
        std::vector<nexus::Entry> entries;
        R_TRY(c.List(generation,path,entries));
        for(const auto& e:entries) items.push_back({e.name,path=="/"?path+e.name:path+"/"+e.name,e.size,e.directory!=0});
    } else {
        fs::FsNativeSd fs; fs::Dir dir;
        R_TRY(fs.GetFsOpenResult());
        R_TRY(fs.OpenDirectory(path,FsDirOpenMode_ReadDirs|FsDirOpenMode_ReadFiles,&dir));
        s64 count{}; R_TRY(dir.GetEntryCount(&count));
        R_UNLESS(count>=0 && count<=65536,Invalid);
        std::vector<FsDirectoryEntry> entries;
        R_TRY(dir.ReadAll(entries));
        for(const auto& e:entries) {
            R_UNLESS(memchr(e.name,0,sizeof(e.name)),Invalid);
            const auto child=path=="/"?path+e.name:path+"/"+e.name;
            R_UNLESS(nexus::VolumePathValid(child),Invalid);
            items.push_back({e.name,child,static_cast<u64>(e.file_size),e.type==FsDirEntryType_Dir});
        }
    }
    std::ranges::sort(items,[](const Item& a,const Item& b){return a.directory!=b.directory?a.directory>b.directory:strcasecmp(a.name.c_str(),b.name.c_str())<0;});
    R_SUCCEED();
}
bool IsUsbPackageGameFolder(std::string_view folder) {
    return nexus::linked_folder::GameFolder(folder);
}

namespace {
bool HasPackageReaderOnSd() {
    fs::FsNativeSd sd;
    fs::File module;
    s64 size{};
    if (R_FAILED(sd.GetFsOpenResult()) ||
        R_FAILED(sd.OpenFile("/bootloader/nexus-eject/ams-mitm.kip", FsOpenMode_Read, &module)) ||
        R_FAILED(module.GetSize(&size)) || size < 256 || size > 8 * 1024 * 1024) return false;
    Sha256Context hash;
    sha256ContextCreate(&hash);
    std::vector<u8> buffer(16 * 1024);
    for (s64 offset = 0; offset < size;) {
        const auto count = std::min<u64>(buffer.size(), size - offset);
        u64 got{};
        if (R_FAILED(module.Read(offset, buffer.data(), count, FsReadOption_None, &got)) || got != count) return false;
        if (!offset && std::memcmp(buffer.data(), "KIP1", 4) != 0) return false;
        sha256ContextUpdate(&hash, buffer.data(), count);
        offset += count;
    }
    std::array<u8,32> digest{};
    sha256ContextGetHash(&hash, digest.data());
    std::array<char,67> receipt{};
    fs::File sidecar;
    u64 got{};
    if (R_SUCCEEDED(sd.OpenFile("/bootloader/nexus-eject/package-reader.sha256", FsOpenMode_Read, &sidecar)) &&
        R_FAILED(sidecar.Read(0, receipt.data(), receipt.size(), FsReadOption_None, &got))) got = 0;
    return nexus::package_playback::RecognizedSdModule(HexId(digest.data(), digest.size()),
        std::string_view(receipt.data(), got));
}

Result CheckLinkReader(nexus::Client& usb, u64 generation, std::string& detail) {
    nexus::Status state{};
    const Result rc = usb.Query(state);
    nexus::Log("link-running-usb-capabilities", rc, state.reserved);
    if (R_FAILED(rc)) {
        detail = "Manager could not contact the running USB service. Restart through the Nexus CFW entry in Hekate and try again."_nx;
        return rc;
    }
    using namespace nexus::package_playback;
    switch (Check(state, generation)) {
        case Support::Ready: return 0;
        case Support::NoDrive:
        case Support::DriveChanged:
            detail = "The USB drive changed or is not ready. Reopen the USB browser and select the game folder again."_nx;
            break;
        case Support::ReaderMissing:
        case Support::BlocksMissing:
            if (HasPackageReaderOnSd()) {
                detail = "The USB package reader is on this SD card, but the running firmware does not report it. Fully restart through Hekate and choose the Nexus CFW entry for your system."_nx;
            } else {
                detail = "The running USB service does not support game-folder linking. Apply the Nexus USB package-playback update to this SD card, then fully restart through its Hekate CFW entry."_nx;
            }
            break;
    }
    return nexus::Unavailable;
}
}

Result LinkUsbPackageFolder(ui::ProgressBox* progress,u64 generation,const std::string& folder,std::string& detail,u64 expected_application,bool quick_link) {
    detail.clear();
    if(!IsUsbPackageGameFolder(folder)) {
        detail="Open the folder for one game. Its base, updates and DLC can be in that folder or in Base, Updates and DLC subfolders."_nx;
        return nexus::Invalid;
    }
    nexus::Client usb;
    R_TRY(CheckLinkReader(usb, generation, detail));
    std::vector<std::string> paths;
    progress->NewTransfer("Finding game files"_nx);
    const auto scanned=nexus::linked_folder::Collect<nexus::Entry>(folder,paths,nexus::Invalid,
        [&](const auto& dir,auto& entries){return usb.List(generation,dir,entries);},
        [&]()->Result{R_TRY(progress->ShouldExitResult());return usb.Check(generation);});
    if(R_FAILED(scanned)) {
        detail="The game folder could not be read completely. Check the USB connection and use a folder containing one game."_nx;
        return scanned;
    }
    if(paths.empty()) {
        detail="No complete NSP, NSZ, XCI or XCZ packages were found in this game folder or its Base, Updates and DLC subfolders."_nx;
        return nexus::Invalid;
    }
    return LinkUsbPackages(progress,generation,paths,detail,expected_application,quick_link);
}
Result LinkUsbPackages(ui::ProgressBox* progress,u64 generation,const std::vector<std::string>& paths,std::string& detail,u64 expected_application,bool quick_link) {
    detail.clear();
    R_UNLESS(!paths.empty() && paths.size()<=nexus::linked_folder::MaxSourcePaths,nexus::Invalid);
    std::set<std::string> destinations,compressed;
    for(const auto& path:paths) {
        auto resolved=nexus::linked_folder::LinkPath(path);
        if(resolved!=path)compressed.insert(nexus::files::Fold(path));
        destinations.insert(nexus::files::Fold(resolved));
    }
    const unsigned prepare_range=compressed.empty()?0:5500;
    size_t prepared{};
    if(destinations.size()>nexus::directplay::MaxPackages) {
        detail="Too many files for one game. Direct Play supports up to "_nx+std::to_string(nexus::directplay::MaxPackages)+" packages, including the base, update and DLC."_nx;
        return nexus::Invalid;
    }
    nexus::Client usb;
    R_TRY(CheckLinkReader(usb, generation, detail));
    std::vector<std::unique_ptr<UsbSource>> readers;
    std::vector<yati::LinkedPackageSource> packages;
    bool used_converted=false;
    std::set<std::string> selected;
    for (const auto& path:paths) {
        if(!nexus::VolumePathValid(path) || path.size()>255 || !nexus::package::Supported(path) || nexus::package::SplitPart(path)) {
            detail="Choose complete game packages with USB paths of 255 bytes or fewer. Prepare split packages with Nexus Game Pack for Windows first."_nx;
            return nexus::Invalid;
        }
        if(!selected.insert(nexus::files::Fold(path)).second)continue;
        auto reader=std::make_unique<UsbSource>(generation,path,&usb);
        R_TRY(reader->GetOpenResult());
        R_UNLESS(reader->Size() && reader->Size()<=INT64_MAX,nexus::Invalid);
        auto resolved=nexus::linked_folder::LinkPath(path);
        const auto kind=nexus::package::Classify(path);
        if(kind==nexus::package::Kind::Nsz || kind==nexus::package::Kind::Xcz) {
            ui::ProgressScope converting(progress,nexus::WorkPart(prepared,compressed.size(),prepare_range),
                                         nexus::WorkPart(prepared+1,compressed.size(),prepare_range));
            auto candidate=std::make_unique<UsbSource>(generation,resolved,&usb);
            auto present=candidate->GetOpenResult();
            if(R_FAILED(present) && present!=MAKERESULT(2,1) && present!=MAKERESULT(140,205))return present;
            yati::LinkedPackageSource existing{candidate.get(),resolved,candidate->Size()};
            const yati::LinkedPackageSource source{reader.get(),path,reader->Size()};
            bool reused_legacy=false;
            if(R_FAILED(present) && kind==nexus::package::Kind::Xcz){
                const auto legacy_path=path.substr(0,path.size()-4)+".nsp";
                auto legacy=std::make_unique<UsbSource>(generation,legacy_path,&usb);
                if(R_SUCCEEDED(legacy->GetOpenResult())){
                    yati::LinkedPackageSource sibling{legacy.get(),legacy_path,legacy->Size()};
                    std::string reason;
                    const auto match=yati::PrepareGameFolderNsp(progress,usb,generation,source,legacy_path,&sibling,reason,quick_link);
                    if(R_SUCCEEDED(match)){
                        resolved=legacy_path;candidate=std::move(legacy);present=0;reused_legacy=true;
                    }else{
                        R_TRY(progress->ShouldExitResult());R_TRY(usb.Check(generation));
                        if(match!=nexus::Invalid)return match;
                    }
                }
            }
            const auto rc=reused_legacy?0:yati::PrepareGameFolderNsp(progress,usb,generation,source,
                                                      resolved,R_SUCCEEDED(present)?&existing:nullptr,detail,quick_link);
            if(R_FAILED(rc)) {
                if(detail.empty())detail="Could not convert this game package. The original was kept."_nx;
                detail+="\n"+path;
                return rc;
            }
            ++prepared;used_converted=true;
            if(R_FAILED(present))candidate=std::make_unique<UsbSource>(generation,resolved,&usb);
            R_TRY(candidate->GetOpenResult());
            reader=std::move(candidate);
        }
        if(std::ranges::any_of(packages,[&](const auto& part){return nexus::package::EqualAscii(part.path,resolved);}))continue;
        packages.push_back({reader.get(),resolved,reader->Size()});
        readers.push_back(std::move(reader));
    }
    yati::InstallOutcome outcome{};
    nexus::install::Diagnostic diagnostic{};
    yati::ConfigOverride cfg{};
    cfg.nexus_target=Target::Usb;
    cfg.nexus_destination_generation=generation;
    cfg.reuse_existing_usb_only=true;
    cfg.linked_usb_package=packages.front().path;
    cfg.linked_usb_package_size=packages.front().size;
    cfg.quick_link=quick_link;
    cfg.diagnostic=&diagnostic;
    cfg.outcome=&outcome;
    ui::ProgressScope linking(progress,prepare_range,10000);
    nexus::Log(quick_link?"link-usb-quick-add":"link-usb-full-check",0,packages.size());
    const auto rc=yati::LinkUsbPackageSet(progress,packages,cfg,expected_application);
    if(R_SUCCEEDED(rc)) {
        detail="Game parts linked: "_nx+std::to_string(outcome.installed_records)+". "_nx+
            "Already linked, installed on other storage, or superseded: "_nx+std::to_string(outcome.skipped_records)+
            ". Keep the linked files at their current paths. You can add another update or DLC later."_nx;
        if(used_converted)detail+="\n"+std::string("The converted game stays in the game folder. Keep any originals used by older links."_nx);
    } else {
        detail=diagnostic.text;
        if(detail.empty())detail="The selected game files could not be linked. Check the USB connection and retry."_nx;
        if(outcome.installed_records)detail+="\nGame parts already added: "_nx+std::to_string(outcome.installed_records)+
            ". Retry the selection to finish the remaining parts."_nx;
    }
    return rc;
}
Result LinkUsbPackage(ui::ProgressBox* progress,u64 generation,const std::string& path,std::string& detail) {
    return LinkUsbPackages(progress,generation,{path},detail);
}
Result Install(ui::ProgressBox* p,bool usb,u64 generation,const std::string& path,Target target,u64 destination_generation,nexus::install::Diagnostic* diagnostic,yati::InstallOutcome* outcome,bool reuse_existing_usb_only) {
    nexus::Log("install-local-source",0,usb?1:0);
    R_UNLESS(!reuse_existing_usb_only || target==Target::Usb,Invalid);
    yati::ConfigOverride cfg{}; cfg.nexus_target=target;cfg.reuse_existing_usb_only=reuse_existing_usb_only;
    cfg.diagnostic=diagnostic;cfg.outcome=outcome;if(outcome)*outcome={};
    if(outcome || reuse_existing_usb_only){cfg.ticket_only=false;cfg.skip_base=false;cfg.skip_patch=false;cfg.skip_addon=false;cfg.skip_data_patch=false;cfg.skip_ticket=false;}
    if(diagnostic){diagnostic->Clear();diagnostic->completion.clear();}
    cfg.nexus_destination_generation=destination_generation;
    // Verify original bytes and retain crypto. Installed content needs the
    // System distribution flag; the original package is never modified.
    cfg.convert_to_standard_crypto=false; cfg.lower_master_key=false; cfg.lower_system_version=false;
    cfg.skip_nca_hash_verify=false;cfg.ignore_distribution_bit=false;
    InstallReceipt receipt;receipt.path=path;receipt.usb_source=usb;
    const auto run=[&](yati::source::Base& source,u64 size)->Result {
        if(target==Target::Usb && !reuse_existing_usb_only){receipt.source_size=size;R_TRY(SaveInstallReceipt(receipt));cfg.receipt=&receipt;}
        const auto result=yati::InstallFromSource(p,&source,path,cfg,size);
        if(target==Target::Usb && !reuse_existing_usb_only){
            receipt.step=R_SUCCEEDED(result)?InstallStep::Complete:InstallStep::Failed;receipt.result=result;
            const auto saved=SaveInstallReceipt(receipt);
            if(R_FAILED(saved)){nexus::Log("P3-install-receipt-save",saved);
                if(diagnostic)diagnostic->completion+="\nRecovery checkpoint could not be saved; keep the source package."_nx;}
        }
        return result;
    };
    if(usb) {
        UsbSource src(generation,path);
        R_TRY(src.GetOpenResult());
        return run(src,src.Size());
    }
    fs::FsNativeSd fs;
    R_TRY(fs.GetFsOpenResult());
    fs::File file;s64 size{};R_TRY(fs.OpenFile(path,FsOpenMode_Read,&file));R_TRY(file.GetSize(&size));
    R_UNLESS(size>0,Invalid);
    if(target==Target::Usb && !reuse_existing_usb_only){receipt.source_size=size;R_TRY(SaveInstallReceipt(receipt));cfg.receipt=&receipt;}
    const auto result=yati::InstallFromFile(p,&fs,path,cfg);
    if(target==Target::Usb && !reuse_existing_usb_only){receipt.step=R_SUCCEEDED(result)?InstallStep::Complete:InstallStep::Failed;receipt.result=result;
        const auto saved=SaveInstallReceipt(receipt);if(R_FAILED(saved)){nexus::Log("P3-install-receipt-save",saved);if(diagnostic)diagnostic->completion+="\nRecovery checkpoint could not be saved; keep the source package.";}}
    return result;
}
Result InstallBatch(ui::ProgressBox* p,bool usb,u64 source_generation,nexus::batch::Report& report,bool reuse_existing_usb_only) {
    namespace batch=nexus::batch;
    // Clear even if destination/source preflight fails before opening a package.
    for(auto& row:report.items)row.detail.clear();
    const auto save_report=[&]{
        // Bounded, local report. Source paths only; never keys, tickets or URLs.
        nexus::Log("batch-progress",report.result,report.Count(batch::State::Installed));
        if(FILE* f=fopen("sdmc:/switch/nexusmanager/batch-last.log","w")){
            fprintf(f,"Nexus Manager batch\nSource: %s\nDestination: %s\nStage: %s\nResult: 0x%08X\n",
                usb?"USB":"SD",nexus::TargetName(report.target),report.stage.c_str(),report.result);
            for(size_t i=0;i<report.items.size();++i){const auto& row=report.items[i];
                fprintf(f,"%zu\t%s\t0x%08X\t%s\n",i+1,batch::StateName(row.state),row.result,row.entry.path.c_str());
                if(!row.detail.empty())fprintf(f,"Details: %s\n",row.detail.c_str());}
            fclose(f);
        }
    };
    const Result rc=[&]() -> Result {
        R_UNLESS(!reuse_existing_usb_only || report.target==Target::Usb,Invalid);
        R_UNLESS(nexus::ValidTarget(report.target) && !report.items.empty() && report.items.size()<=batch::MaxPackages,Invalid);
        batch::Selection validated;
        for(const auto& row:report.items)R_UNLESS(validated.Add(row.entry),Invalid);
        R_UNLESS(validated.Entries().size()==report.items.size(),Invalid);
        report.stage="Check destination"_nx;save_report();
        R_TRY(p->ShouldExitResult());
        u64 destination_generation{};
        nexus::Space space{};
        if(report.target==Target::Usb){
            nexus::Client c;nexus::Status status{};
            R_TRY(nexus::AwaitUsbDestination(c,usb?source_generation:0,status));
            destination_generation=status.generation;
            R_TRY(c.GetSpace(destination_generation,space));
        }else{
            R_TRY(nexus::QueryDestination(report.target,space));
        }
        // Package sizes (especially NSZ/XCZ) are not installed sizes. The existing
        // installer checks actual expanded content space per package.
        const auto check=[&](const batch::Entry& e)->Result{
            p->SetTitle(e.name);
            if(destination_generation){nexus::Client c;R_TRY(c.Check(destination_generation));}
            if(usb){
                nexus::Client c;nexus::Info info{};R_TRY(c.Check(source_generation));
                R_TRY(c.Stat(source_generation,e.path,info));
                R_UNLESS(!info.directory && info.size==e.size,Invalid);
            }else{
                fs::FsNativeSd fs;R_TRY(fs.GetFsOpenResult());
                FsDirEntryType type{};R_TRY(fs.GetEntryType(e.path,&type));R_UNLESS(type==FsDirEntryType_File,Invalid);
                fs::File file;s64 size{};R_TRY(fs.OpenFile(e.path,FsOpenMode_Read,&file));R_TRY(file.GetSize(&size));
                R_UNLESS(size>=0 && static_cast<u64>(size)==e.size,Invalid);
            }
            return 0;
        };
        p->SetActionName("Check batch / "_nx+std::string(nexus::TargetName(report.target)));
        size_t active{};
        return batch::Run(report,[&]{return p->ShouldExitResult();},check,
            [&](const batch::Entry& e){
                u64 total{},done{};for(size_t j=0;j<report.items.size();++j){const auto size=std::max<u64>(report.items[j].entry.size,1);total+=size;if(j<active)done+=size;}
                ui::ProgressScope package_scope(p,nexus::WorkPart(done,total),nexus::WorkPart(done+std::max<u64>(e.size,1),total));
                nexus::install::Diagnostic detail;
                const auto result=Install(p,usb,source_generation,e.path,report.target,destination_generation,&detail,nullptr,reuse_existing_usb_only);
                report.items[active].detail=R_FAILED(result)?detail.text:detail.completion;
                return result;
            },
            [&](size_t i,bool starting){
                if(starting){active=i;p->SetActionName("Install "_nx+std::to_string(i+1)+" / "+std::to_string(report.items.size())+" / "+nexus::TargetName(report.target));
                    p->SetItem(report.items[i].entry.name);p->NewTransfer("Opening package"_nx);}
                else save_report();
            });
    }();
    report.result=rc;save_report();return rc;
}
std::string Locations(const Game& g) {
    std::string s;
    for(size_t i=0;i<3;++i) if(g.bytes[i]) { if(!s.empty())s+=" + ";s+=nexus::TargetName(static_cast<Target>(i)); }
    return s.empty()?"Unavailable / not verified"_nx:s;
}
Result ScanGames(ui::ProgressBox* p,std::vector<Game>& games) {
    // Browsing is an inventory, not a physical-content or integrity check.
    // Fetch current HOME records on every refresh; cached names/icons are
    // loaded by the existing title worker for the visible page only.
    const auto started=armGetSystemTick();
    nexus::startup::Event("L1-library-list","begin");
    std::vector<Game> found;
    const Result rc=[&]() -> Result {
        R_TRY(ns::Initialize());ON_SCOPE_EXIT(ns::Exit());
        std::array<NsApplicationRecord,128> records{};
        std::set<u64> seen;
        s32 offset=0,count=0;
        do {
            R_TRY(p->ShouldExitResult());
            R_TRY(nsListApplicationRecord(records.data(),records.size(),offset,&count));
            R_UNLESS(count>=0 && count<=static_cast<s32>(records.size()) && offset+count<=16384,Invalid);
            for(s32 r=0;r<count;++r){
                const auto id=records[r].application_id;
                R_UNLESS(id,Invalid);
                if(!seen.insert(id).second)continue;
                Game game;game.id=id;
                char name[32];snprintf(name,sizeof(name),"%016lX",id);game.name=name;
                found.push_back(std::move(game));
            }
            offset+=count;
            p->UpdateTransfer(found.size(),found.size());
        }while(count==static_cast<s32>(records.size()));
        R_TRY(p->ShouldExitResult());
        return 0;
    }();
    nexus::startup::Event("L1-library-list","end",rc,armTicksToNs(armGetSystemTick()-started)/1000000);
    if(R_SUCCEEDED(rc))games=std::move(found); // no partial list after error/cancel
    return rc;
}

// Expensive physical location/badge inspection is explicit, never a prerequisite
// for opening My games. Neither this nor the inventory authorizes a mutation:
// TransferGame, recovery and export still perform their own fresh validation.
static Result ScanGameDetails(ui::ProgressBox* p,std::vector<Game>& games,u64 only_application,bool update_badges) {
    R_TRY(ns::Initialize());ON_SCOPE_EXIT(ns::Exit());
    games.clear();
    const bool spl_ready=R_SUCCEEDED(splCryptoInitialize());
    ON_SCOPE_EXIT(if(spl_ready)splCryptoExit());
    keys::Keys keys{};const bool can_identify=spl_ready && R_SUCCEEDED(keys::parse_keys(keys,false));
    Storage sd,nand,usb;
    const std::array<Result,3> available{sd.Open(Target::Sd),nand.Open(Target::Internal),usb.Open(Target::Usb)};
    const std::array<Storage*,3> stores{&sd,&nand,&usb};
    std::array<NsApplicationRecord,128> records{};
    s32 offset=0,count=0;
    do {
        R_TRY(p->ShouldExitResult());
        R_TRY(nsListApplicationRecord(records.data(),records.size(),offset,&count));
        R_UNLESS(count>=0 && count<=static_cast<s32>(records.size()) && offset<16384,Invalid);
        for(s32 r=0;r<count;++r) {
            if(only_application && records[r].application_id!=only_application)continue;
            Game g;g.id=records[r].application_id;
            bool badge_known=R_SUCCEEDED(available[2]),usb_program=false;
            char name[32];snprintf(name,sizeof(name),"%016lX",g.id);g.name=name;
            std::vector<ncm::ContentStorageRecord> metas;
            if(R_SUCCEEDED(ns::GetApplicationRecords(g.id,metas))) {
                std::array<std::set<std::string>,3> seen;
                for(const auto& record:metas) for(size_t t=0;t<3;++t) {
                    if(R_FAILED(available[t]))continue;
                    Meta meta; if(R_FAILED(LoadMeta(stores[t]->db,record.key,meta,true))){if(t==2)badge_known=false;continue;}
                    for(const auto& info:meta.infos) {
                        if(!seen[t].insert(HexId(&info.content_id)).second)continue;
                        u64 size{};ncmContentInfoSizeToU64(&info,&size);
                        bool has{};
                        const auto has_rc=ncmContentStorageHas(&stores[t]->cs,&has,&info.content_id);
                        if(R_FAILED(has_rc)){if(t==2)badge_known=false;continue;}
                        if(!has)continue;
                        if(t==2) {
                            nexus::Client c;char common[FS_MAX_PATH]{};std::string path;nexus::Info physical{};
                            if(R_FAILED(c.Check(usb.generation)) || R_FAILED(ncmContentStorageGetPath(&usb.cs,common,sizeof(common),&info.content_id)) ||
                               !nexus::ContentPath(common,false,path)){badge_known=false;continue;}
                            const auto stat_rc=c.Stat(usb.generation,path,physical);
                            if(stat_rc==MAKERESULT(140,205))continue;
                            if(R_FAILED(stat_rc) || physical.directory || physical.size!=size){badge_known=false;continue;}
                            if(info.content_type==NcmContentType_Program &&
                               (record.key.type==NcmContentMetaType_Application || record.key.type==NcmContentMetaType_Patch))usb_program=true;
                        } else {
                            s64 physical_size{};
                            if(R_FAILED(ncmContentStorageGetSizeFromContentId(&stores[t]->cs,&physical_size,&info.content_id)) || physical_size<0 || static_cast<u64>(physical_size)!=size)continue;
                        }
                        g.bytes[t]+=size;
                        // Carafe packages expose their launch contract outside
                        // the small forwarder RomFS. Match both title and the
                        // exact catalogued program content identity before use.
                        if(g.forwarder_path.empty()&&info.content_type==NcmContentType_Program){
                            const auto content=HexId(&info.content_id);
                            for(const auto& known:nexus::port::KnownPorts)if(known.title==g.id&&!known.program.empty()&&known.program==content){
                                g.forwarder_path="sdmc:"+std::string(known.nro);g.forwarder_args=known.args;
                                g.forwarder_address_space=known.address;g.forwarder_migratable=!known.blocked;break;
                            }
                        }
                        if(can_identify && g.forwarder_path.empty() && info.content_type==NcmContentType_Program)
                            g.forwarder_path=DetectForwarder(*stores[t],info,keys,g);
                    }
                }
                g.location_checked=true;
                if(g.usb_forwarder)g.badge_state=2;
                else if(usb_program)g.badge_state=1;
                else if(badge_known && R_SUCCEEDED(CheckStorage(usb)))g.badge_state=0;
            }
            // Cosmetic cache only. Failure must not fail the library scan or
            // change game content. Other installers are picked up by this scan.
            R_TRY(p->ShouldExitResult());
            if(update_badges){
            const auto badge_rc=UpdateHomeBadge(g,g.badge_state);
            g.icon_pending=R_FAILED(badge_rc);
            if(g.badge_state>=0 && R_SUCCEEDED(badge_rc)) {
                const auto done=FinishHomeRefresh(g.id);if(R_FAILED(done)){g.icon_pending=true;nexus::Log("P3-badge-completion",done,g.id);}
            } else if(g.badge_state>=0) {
                const auto queued=QueueHomeRefresh(g.id);if(R_FAILED(queued))nexus::Log("P3-badge-queue-save",queued,g.id);
            }
            if(R_FAILED(badge_rc))nexus::Log("home-badge-cache",badge_rc,g.id);
            }
            games.push_back(std::move(g));
            if(only_application)R_SUCCEED();
            p->UpdateTransfer(games.size(),offset+count);
        }
        offset+=count;
    } while(count==static_cast<s32>(records.size()));
    // NROs are browsed directory-at-a-time in Homebrew apps. Never recursively
    // walk port assets just to display the installed-title inventory.
    R_SUCCEED();
}

Result InspectGame(ui::ProgressBox* p,u64 application,Game& game){
    R_UNLESS(application,Invalid);
    const auto started=armGetSystemTick();
    nexus::startup::Event("L1-game-details","begin",0,application);
    std::vector<Game> found;
    auto rc=ScanGameDetails(p,found,application,false);
    if(R_SUCCEEDED(rc))rc=p->ShouldExitResult();
    if(R_SUCCEEDED(rc) && (found.size()!=1 || found[0].id!=application))rc=Invalid;
    if(R_SUCCEEDED(rc))game=std::move(found[0]);
    nexus::startup::Event("L1-game-details","end",rc,armTicksToNs(armGetSystemTick()-started)/1000000);
    return rc;
}

Result RefreshHomeBadges(ui::ProgressBox* p){
    std::vector<Game> games;
    return ScanGameDetails(p,games,0,true);
}

static Result CopyGameInSession(ui::ProgressBox* p,u64 app,Target source,Target target,CopyReport* diagnostic,TransferSession& session,TransferProgress* progress=nullptr) {
    CopyReport local;
    auto& report=diagnostic?*diagnostic:local;report={};
    const auto started=armGetSystemTick();
    nexus::Log("move-begin-M4",0,app);
    nexus::Log("move-route-M4",0,static_cast<u64>(source)|(static_cast<u64>(target)<<8));
    session.ready=false;
    const auto result=[&]() -> Result {
    R_TRY(ns::Initialize());ON_SCOPE_EXIT(ns::Exit());
    R_UNLESS(nexus::ValidMove(source,target),Invalid);
    if(source==Target::Usb || target==Target::Usb)R_TRY(nexus::CheckUsbMutationAllowed());
    report.At("Opening the source storage"_nx,"move-open-source");
    auto& src=session.source;auto& dst=session.destination;
    R_TRY(src.Open(source));
    nexus::Destination destination(target);
    report.At("Opening and testing the destination"_nx,"move-open-destination");
    dst.target=target;R_TRY(destination.Open(dst.cs));dst.generation=destination.Generation();
    report.At("Opening the destination game list"_nx,"move-open-metadata");
    R_TRY(ncmOpenContentMetaDatabase(&dst.db,nexus::LogicalStorage(target)));
    report.At("Checking the complete original game"_nx,"move-source-records");
    MoveSourceCheck source_check{dst,report,p};
    std::vector<Meta> metas;R_TRY(AppMetas(app,src,metas,&source_check));
    std::map<std::string,NcmContentInfo> unique;
    // Refuse to overwrite conflicting metadata for the exact same key.
    for(const auto& m:metas) {
        report.At("Comparing existing game information"_nx,"move-compare-metadata");
        bool existing{};R_TRY(ncmContentMetaDatabaseHas(&dst.db,&existing,&m.key));
        if(existing){Meta stored;R_TRY(LoadMeta(dst.db,m.key,stored));R_UNLESS(stored.raw==m.raw,nexus::registration::MetadataConflict);}
        for(const auto& i:m.infos){
            const auto [entry,added]=unique.emplace(HexId(&i.content_id),i);
            R_UNLESS(added || !std::memcmp(&entry->second,&i,sizeof(i)),Invalid);
        }
    }
    u64 required{},total_bytes{};
    for(const auto& [id,info]:unique) {
        report.content=id;report.offset=0;ncmContentInfoSizeToU64(&info,&report.size);
        R_UNLESS(report.size && report.size<=UINT64_MAX-total_bytes,Invalid);total_bytes+=report.size;
        report.At("Checking existing destination files"_nx,"move-check-existing");
        bool has{};R_TRY(InspectContent(dst,info,has));
        if(!has){u64 size{};ncmContentInfoSizeToU64(&info,&size);R_UNLESS(size<=UINT64_MAX-required,Invalid);required+=size;}
    }
    if(progress)R_UNLESS(progress->Begin(total_bytes),Invalid);
    report.At("Checking free space"_nx,"move-check-space");
    nexus::Log("move-required-bytes",0,required);
    s64 free{};R_TRY(ncmContentStorageGetFreeSpaceSize(&dst.cs,&free));
    if(target==Target::Usb){
        nexus::Client c;nexus::Space space{};R_TRY(c.GetSpace(dst.generation,space));
        nexus::Log("move-free-bytes",0,space.free);
        R_UNLESS(required<=space.free,MAKERESULT(2,30));
    }else{nexus::Log("move-free-bytes",0,free>=0?static_cast<u64>(free):UINT64_MAX);R_UNLESS(free>=0 && required<=static_cast<u64>(free),MAKERESULT(2,30));}
    std::vector<u8> buffer(destination.TransferLimit());
    for(const auto& [id,info]:unique) {
        report.content=id;report.offset=0;ncmContentInfoSizeToU64(&info,&report.size);
        report.At("Checking storage before copying"_nx,"move-check-storage");
        R_TRY(p->ShouldExitResult());R_TRY(CheckStorage(src));R_TRY(destination.Validate());
        u64 size{};ncmContentInfoSizeToU64(&info,&size);
        bool has{};R_TRY(InspectContent(dst,info,has));
        if(has){
            {CopyTimer time{report.reuse_verify_us};R_TRY(VerifyPair(p,source,src,dst,info,&report,progress,&session.hashes[id]));}
            report.At("Registering the verified destination file"_nx,"move-register-existing");
            R_TRY(destination.EnsureRegistered(info.content_id,size));
            ++report.verified;
            continue;
        }
        NcmPlaceHolderId ph{};
        report.At("Creating a temporary destination file"_nx,"move-create-placeholder");
        R_TRY(ncmContentStorageGeneratePlaceHolderId(&dst.cs,&ph));
        R_TRY(ncmContentStorageCreatePlaceHolder(&dst.cs,&info.content_id,&ph,size));
        bool owned=true;
        ON_SCOPE_EXIT(if(owned){
            const auto gate=destination.Validate();
            const auto cleanup=R_SUCCEEDED(gate)?ncmContentStorageDeletePlaceHolder(&dst.cs,&ph):gate;
            if(R_FAILED(cleanup))nexus::Log("move-placeholder-cleanup",cleanup,app);
        });
        std::string path;
        report.At("Locating the temporary destination file"_nx,"move-placeholder-path");
        if(target==Target::Usb){
            char common[FS_MAX_PATH]{};
            R_TRY(ncmContentStorageGetPlaceHolderPath(&dst.cs,common,sizeof(common),&ph));
            R_UNLESS(nexus::ContentPath(common,true,path),Invalid);
        }
        const auto label=std::string("Copying to "_nx)+nexus::TargetName(target)+" - file "_nx+std::to_string(report.verified+1)+" of "_nx+std::to_string(unique.size());
        if(progress)progress->Pass(label);else p->NewTransfer(label);
        // One source session per file. The server still checks generation on
        // every bounded Read request; never fall back to a newly mounted drive.
        nexus::Client source_usb;std::string source_path;
        if(source==Target::Usb){R_TRY(source_usb.Check(src.generation));source_path=UsbContentPath(info.content_id);}
        Sha256Context copied;sha256ContextCreate(&copied);
        for(u64 off=0;off<size;){
            report.offset=off;
            report.At("Checking for cancellation"_nx,"move-cancel");
            R_TRY(p->ShouldExitResult());
            const auto count=std::min<u64>(buffer.size(),size-off);
            report.At("Reading the source file"_nx,"move-read-source");
            {CopyTimer time{report.read_us};
                if(source==Target::Usb){
                    u64 actual{};R_TRY(source_usb.Read(src.generation,source_path,off,buffer.data(),count,actual));
                    R_UNLESS(actual==count,Invalid);
                }else R_TRY(ReadContent(source,src.cs,info.content_id,src.generation,off,buffer.data(),count));
            }
            report.At("Writing the destination file"_nx,"move-write-destination");
            {CopyTimer time{report.write_us};R_TRY(destination.Write(dst.cs,ph,path,size,off,buffer.data(),count));}
            {CopyTimer time{report.hash_us};sha256ContextUpdate(&copied,buffer.data(),count);}
            report.copied_bytes+=count;
            off+=count;
            if(progress){R_UNLESS(progress->Advance(count),Invalid);}else p->UpdateTransfer(off,size);
        }
        report.offset=size;
        report.At("Rechecking storage after the copy"_nx,"move-postcopy-check");
        R_TRY(CheckStorage(src));R_TRY(destination.Validate());
        report.At("Flushing the destination file"_nx,"move-flush");
        R_TRY(ncmContentStorageFlushPlaceHolder(&dst.cs));
        report.At("Registering the copied file"_nx,"move-register");
        std::array<u8,32> copied_hash{};sha256ContextGetHash(&copied,copied_hash.data());
        R_TRY(nexus::FinishCopiedNca(owned,
            [&]{return ncmContentStorageRegister(&dst.cs,&info.content_id,&ph);},
            [&]()->Result{
                report.At("Checking the copied file size"_nx,"move-check-size");
                R_TRY(destination.Validate());R_TRY(InspectContent(dst,info,has));R_UNLESS(has,Invalid);
                CopyTimer time{report.verify_us};
                return VerifyCopied(p,dst,info,copied_hash,report,progress);
            },
            [&]()->Result{
                report.At("Removing the verified temporary copy"_nx,"move-collision-placeholder-cleanup");
                R_TRY(destination.Validate());
                return ncmContentStorageDeletePlaceHolder(&dst.cs,&ph);
            }));
        session.hashes[id]=copied_hash;
        report.saved_source_bytes+=size;
        report.At("Confirming destination registration"_nx,"move-ensure-registration");
        R_TRY(destination.EnsureRegistered(info.content_id,size));
        ++report.verified;
        nexus::Log("move-file-verified-M3",0,report.verified);
    }
    // A successful copy changes the launch records, but never deletes the source.
    // Preserve all other keys (base/update/DLC) and reject concurrent changes.
    if(progress)progress->Finish(15,"Saving game information"_nx);
    std::vector<ncm::ContentStorageRecord> records;
    report.At("Reading the current HOME game records"_nx,"move-read-launch-records");
    R_TRY(ns::GetApplicationRecords(app,records));
    for(const auto& m:metas) {
        report.At("Rechecking original game information"_nx,"move-recheck-metadata");
        Meta current;R_TRY(LoadMeta(src.db,m.key,current));R_UNLESS(current.raw==m.raw,Invalid);
        bool found=false;
        for(auto& r:records)if(nexus::SameMetaKey(r.key,m.key)){r.storage_id=nexus::LogicalStorage(target);found=true;}
        R_UNLESS(found,Invalid);
        R_TRY(CheckStorage(src));R_TRY(destination.Validate());
        report.At("Saving destination game information"_nx,"move-set-metadata");
        R_TRY(ncmContentMetaDatabaseSet(&dst.db,&m.key,m.raw.data(),m.raw.size()));
    }
    report.At("Committing destination game information"_nx,"move-commit-metadata");
    R_TRY(ncmContentMetaDatabaseCommit(&dst.db));
    if(target==Target::Usb)for(const auto& meta:metas)
        R_TRY(CheckUsbRecordRouting(p,dst.generation,meta.key,meta.infos));
    report.At("Rechecking storage before publishing"_nx,"move-publication-check");
    R_TRY(CheckStorage(src));R_TRY(destination.Validate());
    report.At("Publishing the verified game to HOME"_nx,"move-publish");
    R_TRY(ns::PushApplicationRecord(app,records.data(),records.size()));
    report.published=true;
    report.At("Refreshing the HOME icon"_nx,"move-home-refresh");
    R_TRY(ns::InvalidateApplicationControlCache(app));
    nexus::Log("verified-copy-published",0,app);
    // Full-byte verification succeeded for every fresh or reused file. Bind it
    // to this operation and these still-open sessions, not a persistent cache.
    session.verified_metas=std::move(metas);session.application=app;
    session.verified_bytes=total_bytes;session.ready=true;
    if(progress)progress->Finish(40,"Finishing transfer"_nx);
    R_SUCCEED();
    }();
    // Preserve the operation's result even when cleanup or log writing fails.
    // No per-chunk SD logging: retain context in memory and save it on return.
    nexus::Log(report.event,result,report.offset);
    const auto elapsed=armTicksToNs(armGetSystemTick()-started)/1000;
    nexus::Log("move-content-size-M3",result,report.size);
    if(!report.content.empty())nexus::Log(("move-content-"+report.content).c_str(),result,app);
    nexus::Log("move-finished-M3",result,report.verified);
    nexus::Log("move-total-us-M3",result,elapsed);
    nexus::Log("move-read-us-M3",result,report.read_us);
    nexus::Log("move-write-us-M3",result,report.write_us);
    nexus::Log("move-hash-us-M3",result,report.hash_us);
    nexus::Log("move-verify-us-M3",result,report.verify_us);
    nexus::Log("move-reuse-verify-us-M3",result,report.reuse_verify_us);
    nexus::Log("move-copied-bytes-M3",result,report.copied_bytes);
    nexus::Log("move-source-reread-saved-bytes-M3",result,report.saved_source_bytes);
    return result;
}
Result CopyGame(ui::ProgressBox* p,u64 app,Target source,Target target,CopyReport* diagnostic) {
    TransferSession session;
    return CopyGameInSession(p,app,source,target,diagnostic,session);
}

static Result RemoveVerifiedSourceInSession(ui::ProgressBox* p,u64 app,Target source,Target target,RemovalReport& report,TransferSession* verified=nullptr,TransferProgress* progress=nullptr) {
    report={};
    const char* event="remove-open";
    u64 stage_value{};
    bool deleting{};
    const auto stage=[&](const char* name,const char* tag,u64 value=0){
        if(std::strcmp(event,tag))nexus::Log(tag,0,value);
        report.stage=name;event=tag;stage_value=value;
        if(progress){if(!deleting)progress->Finish(50,"Finishing move - checking game records"_nx);}
        else p->NewTransfer(name);
    };
    const Result result=[&]() -> Result {
    stage("Open source and destination"_nx,"remove-open",app);
    R_TRY(ns::Initialize());ON_SCOPE_EXIT(ns::Exit());
    R_UNLESS(nexus::ValidMove(source,target),Invalid);
    if(source==Target::Usb || target==Target::Usb)R_TRY(nexus::CheckUsbMutationAllowed());
    TransferSession local;
    auto& session=verified?*verified:local;
    auto& src=session.source;auto& dst=session.destination;
    if(verified){
        R_UNLESS(session.ready && session.application==app && src.target==source && dst.target==target,Invalid);
        session.ready=false; // consume once, including on cancellation/failure
        R_TRY(CheckStorage(src));R_TRY(CheckStorage(dst));
    }else{R_TRY(src.Open(source));R_TRY(dst.Open(target));}
    stage("Find complete source records"_nx,"remove-source-records");
    std::vector<Meta> metas;
    if(verified && session.resuming)metas=session.verified_metas;
    else R_TRY(AppMetas(app,src,metas));
    if(verified){
        R_UNLESS(metas.size()==session.verified_metas.size(),Invalid);
        for(const auto& m:metas)R_UNLESS(std::ranges::any_of(session.verified_metas,[&](const Meta& checked){
            return SameVerifiedMeta(m,checked);
        }),Invalid);
    }
    std::map<std::string,NcmContentInfo> contents;
    stage("Compare destination metadata"_nx,"remove-compare-metadata");
    for(const auto& original:metas) {
        Meta copy;R_TRY(LoadMeta(dst.db,original.key,copy));R_UNLESS(original.raw==copy.raw,Invalid);
        for(const auto& i:original.infos)contents.emplace(HexId(&i.content_id),i);
    }
    const auto all_contents=contents.size();
    stage(verified?"Confirm this operation's verified copy"_nx:"Verify destination files and hashes"_nx,
        verified?"remove-current-verification-M4":"remove-verify-pairs");
    for(const auto& [id,info]:contents){
        R_TRY(p->ShouldExitResult());R_TRY(CheckStorage(src));R_TRY(CheckStorage(dst));
        bool exists{};R_TRY(InspectContent(dst,info,exists));R_UNLESS(exists,Invalid);
        if(verified){R_TRY(InspectContent(src,info,exists));R_UNLESS(exists || session.resuming,Invalid);}
        else R_TRY(VerifyPair(p,source,src,dst,info));
    }
    // Validate every pair first, then ensure every destination registration
    // before any source metadata/file is deleted (including shared content).
    stage("Ensure destination USB registration"_nx,"remove-ensure-registration-P2");
    if(target==Target::Usb)for(const auto& [id,info]:contents){
        R_TRY(p->ShouldExitResult());
        u64 size{};ncmContentInfoSizeToU64(&info,&size);
        R_UNLESS(size && size<=INT64_MAX,Invalid);
        R_TRY(nexus::EnsureUsbContentRegistered(dst.generation,info.content_id,static_cast<s64>(size)));
    }
    // Retain any NCA referenced by another metadata record.
    stage("Count shared content references"_nx,"remove-count-references");
    s32 total{},count{};
    R_TRY(ncmContentMetaDatabaseList(&src.db,&total,&count,nullptr,0,NcmContentMetaType_Unknown,0,0,UINT64_MAX,NcmContentInstallType_Unknown));
    R_UNLESS(total>=0 && total<=65536,Invalid);
    std::vector<NcmContentMetaKey> keys(total);
    stage("Read shared content references"_nx,"remove-list-references",total);
    R_TRY(ncmContentMetaDatabaseList(&src.db,&total,&count,keys.data(),keys.size(),NcmContentMetaType_Unknown,0,0,UINT64_MAX,NcmContentInstallType_Unknown));
    R_UNLESS(count==static_cast<s32>(keys.size()) && count==total,Invalid);
    for(const auto& key:keys){
        R_TRY(p->ShouldExitResult());
        if(std::ranges::any_of(metas,[&](const Meta& m){return nexus::SameMetaKey(m.key,key);}))continue;
        stage("Check another record for shared files"_nx,"remove-check-reference",key.id);
        // Do not load whole unrelated database values or validate their unused
        // dependency tails. Only a complete, bounded ContentInfo table can
        // establish shared-file references. Errors still block ALL deletion.
        SharedReferenceReader reader{p,src,key};
        R_TRY(nexus::installed_move::VisitReferences<NcmContentInfo>(reader,[&](const NcmContentInfo& info){
            contents.erase(HexId(&info.content_id));
        },Invalid));
    }
    report.shared=all_contents-contents.size();
    stage("Recheck metadata and device"_nx,"remove-recheck-metadata");
    R_TRY(CheckStorage(src));R_TRY(CheckStorage(dst));
    for(const auto& m:metas){
        Meta a,b;bool present{};R_TRY(ncmContentMetaDatabaseHas(&src.db,&present,&m.key));
        if(present){R_TRY(LoadMeta(src.db,m.key,a));R_UNLESS(SameVerifiedMeta(a,m),Invalid);}
        else R_UNLESS(session.resuming && source==Target::Internal,Invalid);
        R_TRY(LoadMeta(dst.db,m.key,b));R_UNLESS(SameVerifiedMeta(b,m),Invalid);
    }
    std::vector<ncm::ContentStorageRecord> published;R_TRY(ns::GetApplicationRecords(app,published));
    stage("Confirm destination launch records"_nx,"remove-check-launch-records");
    for(const auto& m:metas)R_UNLESS(std::ranges::any_of(published,[&](const auto& r){
        return r.storage_id==nexus::LogicalStorage(target) && nexus::SameMetaKey(r.key,m.key);
    }),Invalid);
    // Resolve/validate every deletion candidate before removing any source data.
    // Never use routed NCM Delete for USB: it may select the verified SD copy.
    std::map<std::string,std::string> source_paths;
    stage("Validate physical source deletion paths"_nx,"remove-preflight-paths");
    if(source==Target::Usb)for(const auto& [id,info]:contents){
        const auto path=UsbContentPath(info.content_id);u64 size{};ncmContentInfoSizeToU64(&info,&size);
        R_UNLESS(nexus::RegisteredFilePath(path),Invalid);
        bool exists{};R_TRY(InspectContent(src,info,exists));
        if(!exists){R_UNLESS(session.resuming,Invalid);continue;}
        nexus::Client c;nexus::Info physical{};R_TRY(c.Check(src.generation));
        R_TRY(c.Stat(src.generation,path,physical));
        R_UNLESS(!physical.directory && physical.size==size,Invalid);
        source_paths.emplace(id,std::move(path));
    }
    R_TRY(p->ShouldExitResult());
    // Never remove the logical SD DB: USB and real SD can both depend on it,
    // including copies outside this move. InternalUser has its own database.
    if(source==Target::Usb || target==Target::Usb)R_TRY(nexus::CheckUsbMutationAllowed());
    deleting=true;
    if(progress)progress->Finish(60,std::string("Removing original from "_nx)+nexus::TargetName(source));
    else p->SetActionName(std::string("Removing original from "_nx)+nexus::TargetName(source));
    if(source==Target::Internal && !nexus::ShareMetadata(source,target)){
        stage("Remove original internal metadata"_nx,"remove-internal-metadata");
        report.removal_started=true;
        for(const auto& m:metas){bool present{};R_TRY(ncmContentMetaDatabaseHas(&src.db,&present,&m.key));
            if(present){R_TRY(ncmContentMetaDatabaseRemove(&src.db,&m.key));}
            else R_UNLESS(session.resuming,Invalid);}

        R_TRY(ncmContentMetaDatabaseCommit(&src.db));
    }
    for(const auto& [id,info]:contents) {
        stage("Remove verified source file"_nx,"remove-file",report.removed);
        R_TRY(p->ShouldExitResult());R_TRY(CheckStorage(src));R_TRY(CheckStorage(dst));
        if(source==Target::Usb || target==Target::Usb)R_TRY(nexus::CheckUsbMutationAllowed());
        bool present{};R_TRY(InspectContent(src,info,present));
        if(!present){R_UNLESS(session.resuming,Invalid);continue;}
        report.removal_started=true;
        if(source==Target::Usb){
            const auto& path=source_paths.at(id);u64 size{};ncmContentInfoSizeToU64(&info,&size);
            nexus::Client c;R_TRY(c.DeleteRegistered(src.generation,path,size));
        }else{
            R_TRY(ncmContentStorageDelete(&src.cs,&info.content_id));
        }
        bool remaining{};R_TRY(InspectContent(src,info,remaining));R_UNLESS(!remaining,Invalid);
        ++report.removed;
        if(progress)progress->Finish(60+static_cast<unsigned>(35*report.removed/std::max<size_t>(1,contents.size())),
            std::string("Removing original from "_nx)+nexus::TargetName(source));
    }
    if(source==Target::Usb){
        std::vector<NcmContentId> removed;for(const auto& [id,info]:contents)removed.push_back(info.content_id);
        stage("Checking the saved USB links"_nx,"LR1-move-remove-routes");
        R_TRY(RemoveDeletedUsbRouting(p,src.generation,removed,{app}));
    }
    stage("Refresh HOME menu cache"_nx,"remove-refresh-cache",report.removed);
    R_TRY(ns::InvalidateApplicationControlCache(app));
    nexus::Log("source-content-removed",0,app);
    R_SUCCEED();
    }();
    if(R_FAILED(result)){nexus::Log(event,result,stage_value);nexus::Log("remove-count-M4",result,report.removed);}
    return result;
}
Result RemoveVerifiedSource(ui::ProgressBox* p,u64 app,Target source,Target target,RemovalReport& report) {
    // Independent cleanup never trusts an old copy/previous run: full rehash.
    return RemoveVerifiedSourceInSession(p,app,source,target,report);
}
Result TransferGame(ui::ProgressBox* p,u64 app,Target source,Target target,bool move,TransferReport& report) {
    nexus::diagnostics::Operation diagnostic_operation("transfer-game");
    const auto operation=[&]()->Result{
    report={};report.move=move;
    p->SetActionName(std::string(move?"Moving: "_nx:"Copying: "_nx)+nexus::TargetName(source)+" -> "+nexus::TargetName(target));
    TransferSession session;TransferProgress progress(p);
    std::vector<MoveCheckpoint> pending;R_TRY(PendingMoves(pending));
    if(std::any_of(pending.begin(),pending.end(),[&](const auto& c){return c.application==app;})){
        report.copy.stage="Finish this game's interrupted move in Help & recovery first"_nx;return Invalid;
    }
    R_TRY(p->ShouldExitResult());
    R_TRY(CopyGameInSession(p,app,source,target,&report.copy,session,&progress));
    // No UI gap or unprotected second worker between copy and removal. CopyGame
    // must finish registration AND HOME publication before cleanup is allowed.
    if(move){
        report.phase=TransferPhase::Remove;
        MoveCheckpoint checkpoint;checkpoint.application=app;checkpoint.source=source;checkpoint.destination=target;
        std::map<std::string,NcmContentInfo> files;
        for(const auto& m:session.verified_metas){checkpoint.records.push_back({m.key,m.raw});for(const auto& i:m.infos)files.emplace(HexId(&i.content_id),i);}
        for(const auto& [id,info]:files){const auto h=session.hashes.find(id);R_UNLESS(h!=session.hashes.end(),Invalid);checkpoint.files.push_back({info,h->second});}
        report.removal.stage="Saving the move recovery checkpoint"_nx;
        R_TRY(SaveMoveCheckpoint(checkpoint));report.recovery_saved=true;
        R_TRY(p->ShouldExitResult());
        const auto start=armGetSystemTick();
        const auto result=RemoveVerifiedSourceInSession(p,app,source,target,report.removal,&session,&progress);
        nexus::Log("move-finish-remove-total-us-M4",result,armTicksToNs(armGetSystemTick()-start)/1000);
        R_TRY(result);
        R_TRY(CompleteMoveCheckpoint(checkpoint));report.recovery_saved=false;
        report.copy.final_reread_saved_bytes=session.verified_bytes*2;
        nexus::Log("move-final-reread-saved-bytes-M4",0,report.copy.final_reread_saved_bytes);
    }
    report.phase=TransferPhase::Complete;
    if(source==Target::Usb||target==Target::Usb)BackupConsoleRoutingAfterChange();
    progress.Finish(100,move?"Move complete"_nx:"Copy complete"_nx);
    R_SUCCEED();

    };
    const auto result=operation();
    if(!p || !p->ShouldExit())nexus::reports::QueueFailure("transfer",result);
    return result;
}
Result ResumeMove(ui::ProgressBox* p,const MoveCheckpoint& selected,TransferReport& report){
    nexus::diagnostics::Operation diagnostic_operation("resume-move");
    const auto operation=[&]()->Result{
    report={};report.move=true;report.phase=TransferPhase::Remove;report.recovery_saved=true;
    // Load again from disk: a UI row is not an authorization token.
    std::vector<MoveCheckpoint> pending;R_TRY(PendingMoves(pending));
    auto it=std::find_if(pending.begin(),pending.end(),[&](const auto& c){return c.application==selected.application && c.sequence==selected.sequence;});
    R_UNLESS(it!=pending.end(),Invalid);const auto& c=*it;
    R_TRY(ns::Initialize());ON_SCOPE_EXIT(ns::Exit());
    if(c.source==Target::Usb || c.destination==Target::Usb)R_TRY(nexus::CheckUsbMutationAllowed());
    TransferSession session;session.application=c.application;session.resuming=true;
    auto& src=session.source;auto& dst=session.destination;R_TRY(src.Open(c.source));R_TRY(dst.Open(c.destination));
    report.removal.stage="Checking current game records"_nx;
    R_TRY(AppMetas(c.application,dst,session.verified_metas));R_UNLESS(session.verified_metas.size()==c.records.size(),Invalid);
    std::map<std::string,NcmContentInfo> contents;
    for(const auto& m:session.verified_metas){
        R_UNLESS(std::any_of(c.records.begin(),c.records.end(),[&](const auto& r){return nexus::SameMetaKey(r.key,m.key)&&r.raw==m.raw;}),Invalid);
        bool present{};R_TRY(ncmContentMetaDatabaseHas(&src.db,&present,&m.key));
        if(present){Meta original;R_TRY(LoadMeta(src.db,m.key,original));R_UNLESS(SameVerifiedMeta(original,m),Invalid);}
        else R_UNLESS(c.source==Target::Internal,Invalid);
        for(const auto& info:m.infos){auto [found,added]=contents.emplace(HexId(&info.content_id),info);R_UNLESS(added||!memcmp(&found->second,&info,sizeof(info)),Invalid);}
        if(c.destination==Target::Usb)R_TRY(CheckUsbRecordRouting(p,dst.generation,m.key,m.infos));
    }
    R_UNLESS(contents.size()==c.files.size(),Invalid);u64 bytes{};
    for(const auto& f:c.files){const auto found=contents.find(HexId(&f.info.content_id));R_UNLESS(found!=contents.end()&&!memcmp(&found->second,&f.info,sizeof(f.info)),Invalid);
        u64 size{};ncmContentInfoSizeToU64(&f.info,&size);R_UNLESS(size&&size<=UINT64_MAX-bytes,Invalid);bytes+=size;}
    TransferProgress progress(p);R_UNLESS(progress.Begin(bytes),Invalid);
    for(const auto& f:c.files){
        R_TRY(p->ShouldExitResult());R_TRY(CheckStorage(src));R_TRY(CheckStorage(dst));
        report.removal.stage="Rechecking the destination before removing originals"_nx;
        progress.Pass(report.removal.stage);std::array<u8,32> hash{};R_TRY(HashContent(p,c.destination,dst,f.info,hash,nullptr,&progress));R_UNLESS(hash==f.hash,Invalid);
        bool present{};R_TRY(InspectContent(src,f.info,present));
        if(present){progress.Pass("Checking remaining originals"_nx);R_TRY(HashContent(p,c.source,src,f.info,hash,nullptr,&progress));R_UNLESS(hash==f.hash,Invalid);}
        else {u64 size{};ncmContentInfoSizeToU64(&f.info,&size);R_UNLESS(progress.work.Advance(size),Invalid);progress.Show();}
    }
    session.ready=true;
    R_TRY(RemoveVerifiedSourceInSession(p,c.application,c.source,c.destination,report.removal,&session,&progress));
    R_TRY(CompleteMoveCheckpoint(c));report.recovery_saved=false;report.phase=TransferPhase::Complete;
    if(c.source==Target::Usb||c.destination==Target::Usb)BackupConsoleRoutingAfterChange();
    progress.Finish(100,"Move complete"_nx);return 0;

    };
    const auto result=operation();
    if(!p || !p->ShouldExit())nexus::reports::QueueFailure("transfer",result);
    return result;
}
Result ScanPlaceholders(ui::ProgressBox* p,Target target,std::vector<Placeholder>& result) {
    result.clear();Storage s;R_TRY(s.Open(target,false));
    std::vector<NcmPlaceHolderId> ids(4096);s32 count{};
    R_TRY(ncmContentStorageListPlaceHolder(&s.cs,ids.data(),ids.size(),&count));
    R_UNLESS(count>=0 && count<static_cast<s32>(ids.size()),Invalid);
    for(s32 i=0;i<count;++i) {
        R_TRY(p->ShouldExitResult());
        s64 size{};R_TRY(ncmContentStorageGetSizeFromPlaceHolderId(&s.cs,&size,&ids[i]));
        R_UNLESS(size>=0,Invalid);
        if(target==Target::Usb) {
            nexus::Client c;nexus::Info info{};char common[FS_MAX_PATH]{};std::string path;
            R_TRY(c.Check(s.generation));
            R_TRY(ncmContentStorageGetPlaceHolderPath(&s.cs,common,sizeof(common),&ids[i]));
            R_UNLESS(nexus::ContentPath(common,true,path),Invalid);
            R_TRY(c.Stat(s.generation,path,info));
            R_UNLESS(!info.directory && info.size==static_cast<u64>(size),Invalid);
        }
        result.push_back({target,ids[i],size,s.generation});
    }
    R_SUCCEED();
}
Result RemovePlaceholder(const Placeholder& item) {
    if(item.target==Target::Usb)R_TRY(nexus::CheckUsbMutationAllowed());
    Storage s;R_TRY(s.Open(item.target,false));
    if(item.target==Target::Usb){
        R_UNLESS(s.generation==item.generation,nexus::Unavailable);
        ncmContentStorageClose(&s.cs);s.cs={};R_TRY(nexus::CheckUsbFirmware());
        R_TRY(serviceDispatchIn(ncmGetServiceSession(),65031,item.generation,
            .out_num_objects=1,.out_objects=&s.cs.s));
    }
    bool exists{};s64 size{};
    R_TRY(ncmContentStorageHasPlaceHolder(&s.cs,&exists,&item.id));
    R_UNLESS(exists,Invalid);
    R_TRY(ncmContentStorageGetSizeFromPlaceHolderId(&s.cs,&size,&item.id));
    R_UNLESS(nexus::SamePlaceholderSnapshot(item.generation,s.generation,item.size,size,exists),Invalid);
    if(item.target==Target::Usb) {
        nexus::Client c;nexus::Info info{};char common[FS_MAX_PATH]{};std::string path;
        R_TRY(c.Check(s.generation));
        R_TRY(ncmContentStorageGetPlaceHolderPath(&s.cs,common,sizeof(common),&item.id));
        R_UNLESS(nexus::ContentPath(common,true,path),Invalid);
        R_TRY(c.Stat(s.generation,path,info));
        R_UNLESS(!info.directory && info.size==static_cast<u64>(size),Invalid);
    }
    // Specific placeholder only. Never CleanupAll, registered NCAs, save data,
    // ticket databases, filesystem recursion or BuiltInSystem storage.
    R_TRY(ncmContentStorageDeletePlaceHolder(&s.cs,&item.id));
    nexus::Log("reviewed-placeholder-removed",0,item.size);
    R_SUCCEED();
}
MetadataStage::~MetadataStage() {
    if(owned)ncmContentStorageDeletePlaceHolder(&cs,&id);
    ncmContentStorageClose(&cs);
}
Result MetadataStage::Open(const std::string& common,fs::FsPath& native) {
    std::string path;
    R_UNLESS(nexus::ContentPath(common,true,path)||nexus::ContentPath(common,false,path),Invalid);
    nexus::Client c;nexus::Status status{};nexus::Info info{};
    R_TRY(c.Query(status));R_UNLESS(status.Available(),nexus::Unavailable);
    R_TRY(c.Stat(status.generation,path,info));
    R_UNLESS(!info.directory && info.size>=0xC00 && info.size<=64*1024*1024,Invalid);
    return OpenRange(info.size,[&](u64 offset,void* data,size_t count) -> Result {
        u64 actual{};R_TRY(c.Read(status.generation,path,offset,data,count,actual));R_UNLESS(actual==count,Invalid);return 0;
    },native);
}
Result MetadataStage::OpenRange(u64 size,const std::function<Result(u64,void*,size_t)>& read,fs::FsPath& native) {
    const auto trace=[](const char* stage,Result rc,u64 value=0){if(R_FAILED(rc))nexus::Log(stage,rc,value);return rc;};
    R_UNLESS(!owned && size>=0xC00 && size<=64*1024*1024,Invalid);
    R_TRY(trace("meta-stage-open-content-storage",ncmOpenContentStorage(&cs,NcmStorageId_BuiltInUser),size));
    R_TRY(trace("meta-stage-generate-placeholder",ncmContentStorageGeneratePlaceHolderId(&cs,&id),size));
    NcmContentId cid{};memcpy(&cid,&id,sizeof(cid));
    R_TRY(trace("meta-stage-create-placeholder",ncmContentStorageCreatePlaceHolder(&cs,&cid,&id,size),size));owned=true;
    std::vector<u8> buffer(1024*1024);
    for(u64 off=0;off<size;) {
        const auto count=std::min<u64>(buffer.size(),size-off);
        R_TRY(trace("meta-stage-read-source",read(off,buffer.data(),count),off));
        R_TRY(trace("meta-stage-write-placeholder",ncmContentStorageWritePlaceHolder(&cs,&id,off,buffer.data(),count),off));off+=count;
    }
    R_TRY(trace("meta-stage-flush-placeholder",ncmContentStorageFlushPlaceHolder(&cs),size));
    return trace("meta-stage-get-placeholder-path",ncmContentStorageGetPlaceHolderPath(&cs,native,sizeof(native),&id),size);
}
}
