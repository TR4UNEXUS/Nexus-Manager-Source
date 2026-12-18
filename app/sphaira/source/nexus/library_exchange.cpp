// SPDX-License-Identifier: GPL-3.0-or-later
#include "nexus/library_exchange.hpp"
#include "nexus/library_text.hpp"
#include "nexus/automatic_library.hpp"
#include "nexus/pc_direct_play.hpp"
#include "nexus/shared_library_format.hpp"
#include "nexus/mod_contents.hpp"
#include "nexus/usb_mod_index.hpp"
#include <sys/stat.h>
#include "nexus/paired_removal.hpp"
#include "nexus/port_manager.hpp"
#include "nexus/file_manager.hpp"
#include "nexus/transfer_policy.hpp"
#include "yati/nx/ns.hpp"
#include "nexus/lifecycle.hpp"
#include "defines.hpp"
#include "title_info.hpp"
#include "image.hpp"
#include <algorithm>
#include <charconv>
#include <cstdio>
#include <dirent.h>
#include <unistd.h>
#include <map>
#include <mutex>

namespace sphaira::nexusapp::exchange {
namespace {
constexpr size_t Limit=8*1024*1024;
constexpr char Export[]="sdmc:/switch/nexusmanager/pc-library/library.tsv";
constexpr char Inbox[]="sdmc:/switch/nexusmanager/pc-requests";
std::set<u64> mod_games;
std::string session;
std::mutex review_mutex;
std::optional<Request> wifi_review;
PairedRemoval<CleanupItem> paired_removal;
std::map<std::string,CleanupItem> offered;
std::map<std::string,std::shared_ptr<const nexusports::Port>> offered_nros;
std::string Hex(const void* data,size_t length){
    static constexpr char digits[]="0123456789abcdef";std::string text;text.reserve(2*length);
    auto bytes=static_cast<const u8*>(data);
    for(size_t i=0;i<length;i++){text+=digits[bytes[i]>>4];text+=digits[bytes[i]&15];}
    return text;
}
std::string Id(u64 value){char text[17];std::snprintf(text,sizeof(text),"%016llx",static_cast<unsigned long long>(value));return text;}
using nexus::librarytext::Display;
std::string Name(u64 id,const std::string& fallback,std::vector<u8>* icon=nullptr){
    const auto cached=title::GetCachedTitleName(id,icon);
    if(!cached.empty()&&(!icon||!icon->empty()))return Display(cached);
    auto c=std::make_unique<NsApplicationControlData>();u64 size{};NacpLanguageEntry* e{};
    if(R_FAILED(nsGetApplicationControlData(NsApplicationControlSource_Storage,id,c.get(),sizeof(*c),&size))||
       size<sizeof(c->nacp)||size>sizeof(*c))return Display(cached.empty()?fallback:cached);
    if(icon&&icon->empty())icon->assign(c->icon,c->icon+(size-sizeof(c->nacp)));
    if(!cached.empty())return Display(cached);
    if(c->nacp.titles_data_format||R_FAILED(nacpGetLanguageEntry(&c->nacp,&e))||!e)return Display(fallback);
    auto len=strnlen(e->name,sizeof(e->name));return len&&len<sizeof(e->name)?Display({e->name,len}):Display(fallback);
}
Result WriteLocal(const std::string& text,const char* dest=Export){
    R_TRY(fs::FsNativeSd().CreateDirectoryRecursively("/switch/nexusmanager/pc-library"));
    const auto tmp=std::string(dest)+".tmp";
    FILE* f=fopen(tmp.c_str(),"wb");R_UNLESS(f,nexus::Unavailable);
    const bool saved=fwrite(text.data(),1,text.size(),f)==text.size()&&fflush(f)==0&&fsync(fileno(f))==0;
    const auto closed=fclose(f);R_UNLESS(saved&&!closed,nexus::Unavailable);
    // The FTP/MTP server starts only after this step succeeds.
    if(unlink(dest)&&errno!=ENOENT)return nexus::Unavailable;
    return rename(tmp.c_str(),dest)?nexus::Unavailable:0;
}
// Each transport reads the same bounded pages. The session prevents a stale
// thumbnail from being shown against a later scan.
struct ArtworkPages {
    std::string header,body,hashes;
    unsigned pages{};
    bool stopped{};
    explicit ArtworkPages(const std::string& id):header("NXICONS1\t"+id+"\n"),body(header){}
    void Flush(){
        if(body==header||stopped)return;
        char dest[96];std::snprintf(dest,sizeof(dest),"sdmc:/switch/nexusmanager/pc-library/icons-%04u.tsv",pages);
        if(pages>=1000||R_FAILED(WriteLocal(body,dest))){stopped=true;return;}
        std::array<u8,32> hash{};
        sha256CalculateHash(hash.data(),body.data()+header.size(),body.size()-header.size());
        hashes+=Hex(hash.data(),hash.size())+"\n";
        ++pages;body=header;
    }
    void PruneOlderPages()const{
        constexpr char folder[]="sdmc:/switch/nexusmanager/pc-library";
        DIR* dir=opendir(folder);if(!dir)return;
        ON_SCOPE_EXIT(closedir(dir));
        while(auto* entry=readdir(dir)){
            std::string_view name(entry->d_name);
            if(name.size()!=14||!name.starts_with("icons-")||!name.ends_with(".tsv"))continue;
            unsigned page{};auto digits=name.substr(6,4);
            auto parsed=std::from_chars(digits.data(),digits.data()+digits.size(),page);
            if(parsed.ec!=std::errc{}||parsed.ptr!=digits.data()+digits.size()||page<pages)continue;
            const auto path=std::string(folder)+"/"+std::string(name);
            FILE* f=fopen(path.c_str(),"rb");if(!f)continue;
            char magic[9]{};const bool ours=fread(magic,1,sizeof(magic),f)==sizeof(magic)&&!memcmp(magic,"NXICONS1\t",sizeof(magic));
            fclose(f);if(ours)unlink(path.c_str());
        }
    }
    void Add(const std::string& key,const std::vector<u8>& encoded){
        if(stopped||encoded.empty())return;
        auto full=ImageLoadIcon(encoded);if(full.data.empty())return;
        auto small=ImageResize(full.data,full.w,full.h,48,48);if(small.data.empty())return;
        auto jpg=ImageConvertToJpg(small.data,48,48);
        if(jpg.data.empty()||jpg.data.size()>16384)return;
        if(body.size()+key.size()+2*jpg.data.size()+2>512*1024)Flush();
        if(!stopped)body+=key+"\t"+Hex(jpg.data.data(),jpg.data.size())+"\n";
    }
};
constexpr char SlotA[]="/nexus/library-a.map",SlotB[]="/nexus/library-b.map";
struct Header { char magic[8];u64 serial{},size{};std::array<u8,32> hash{}; };
static_assert(sizeof(Header)==56);
Result ReadSlot(nexus::Client& usb,u64 generation,const char* path,Header& valid,bool& exists){
    nexus::Info info{};auto rc=usb.Stat(generation,path,info);
    if(rc==MAKERESULT(140,205)||rc==MAKERESULT(2,1))return 0;
    R_TRY(rc);R_UNLESS(!info.directory,nexus::Invalid);exists=true;
    if(info.size<sizeof(Header))return 0;
    Header h{};u64 got{};R_TRY(usb.Read(generation,path,0,&h,sizeof(h),got));
    if(got!=sizeof(h)||memcmp(h.magic,"NXMAP001",8)||!h.serial||!h.size||h.size>Limit||h.size>info.size-sizeof(h))return 0;
    std::string data(h.size,'\0');R_TRY(usb.Read(generation,path,sizeof(h),data.data(),data.size(),got));
    std::array<u8,32> hash{};sha256CalculateHash(hash.data(),data.data(),data.size());
    if(got==data.size()&&hash==h.hash)valid=h;return 0;
}
}
void ResolveNames(std::vector<Game>& games){
    if(R_FAILED(ns::Initialize()))return;ON_SCOPE_EXIT(ns::Exit());
    for(auto& g:games)g.name=Name(g.id,g.name);
}
Result SaveBootMap(const UsbImportScan& scan,const std::atomic_bool& cancel){
    R_UNLESS(scan.complete&&!scan.ignored_meta&&!scan.unreadable_ncas&&!cancel.load(),nexus::Unavailable);
    nexus::Client usb;R_TRY(usb.Check(scan.generation));
    const bool names=R_SUCCEEDED(ns::Initialize());ON_SCOPE_EXIT(if(names)ns::Exit());
    std::string text="NXUSB1\n";std::map<u64,std::string> names_by_id;
    for(const auto& t:scan.titles){
        if(cancel.load())return nexus::Unavailable;
        const auto app=t.record.application_id;if(!app||t.meta_path.empty())continue;
        auto [it,added]=names_by_id.try_emplace(app);if(added)it->second=names?Name(app,Id(app)):Id(app);
        u64 size{};for(const auto& c:t.record.content){u64 n{};ncmContentInfoSizeToU64(&c.info,&n);size+=n;}
        text+="title\t"+Id(app)+"\t"+Id(t.record.key.id)+"\t"+std::to_string(t.record.key.type)+"\t"+std::to_string(t.record.key.version)+"\t"+std::to_string(size)+"\t"+it->second+"\n";
        R_UNLESS(text.size()<=Limit,nexus::Invalid);
    }
    nexus::Info dir{};const auto stat=usb.Stat(scan.generation,"/nexus",dir);
    if(stat==MAKERESULT(140,205)||stat==MAKERESULT(2,1)){R_TRY(usb.CreateDirectory(scan.generation,"/nexus"));}else{R_TRY(stat);R_UNLESS(dir.directory,nexus::Invalid);}
    Header a{},b{},next{};bool ea{},eb{};
    R_TRY(ReadSlot(usb,scan.generation,SlotA,a,ea));R_TRY(ReadSlot(usb,scan.generation,SlotB,b,eb));
    const auto& newest=a.serial>=b.serial?a:b;
    sha256CalculateHash(next.hash.data(),text.data(),text.size());
    if(newest.serial&&newest.hash==next.hash)return SaveAutomaticLibrary(scan,cancel,names_by_id);
    R_UNLESS(!cancel.load()&&newest.serial<UINT64_MAX,nexus::Unavailable);
    const bool first=a.serial<=b.serial;const auto* dest=first?SlotA:SlotB;
    if(!(first?ea:eb))R_TRY(usb.CreateFile(scan.generation,dest,sizeof(Header)+text.size()));
    Header invalid{};R_TRY(usb.Write(scan.generation,dest,0,&invalid,sizeof(invalid)));
    R_TRY(usb.Write(scan.generation,dest,sizeof(Header),text.data(),text.size()));R_TRY(usb.Flush(scan.generation));
    memcpy(next.magic,"NXMAP001",8);next.size=text.size();next.serial=newest.serial+1;
    R_TRY(usb.Write(scan.generation,dest,0,&next,sizeof(next)));R_TRY(usb.Flush(scan.generation));
    Header saved{};bool exists{};R_TRY(ReadSlot(usb,scan.generation,dest,saved,exists));
    R_UNLESS(exists&&saved.serial==next.serial&&saved.hash==next.hash,nexus::Invalid);
    return SaveAutomaticLibrary(scan,cancel,names_by_id);
}
Result SaveModContents(ui::ProgressBox* p,u64 gen){
    modcontents::Listing list;
    R_TRY(modcontents::Scan(p,gen,list));
    auto text=modcontents::Encode(list);
    R_UNLESS(text.size()<=Limit,nexus::Invalid);
    return WriteLocal(text,"sdmc:/switch/nexusmanager/pc-library/mods.tsv");
}
void InvalidateConnection(){
    mod_games.clear();session.clear();offered.clear();offered_nros.clear();
}
Result PrepareConnection(ui::ProgressBox* p,u64 gen,const std::string& ticket_result){
    InvalidateConnection();
    std::string nro_choices;std::array<u8,16> token{};randomGet(token.data(),token.size());
    const auto id=Hex(token.data(),token.size());std::string out="NXREMOTE1\t"+id+"\n";
    out+="notice\tWi-Fi installs to SD card and system memory available\nnotice\tMods contents listing available\nnotice\tPaired SD and USB browsers available\nnotice\tBrowser deletion available\nnotice\tPaired cleanup available\nnotice\tPaired game saves available\nnotice\tSave file listings available\n";
    if(gen){
        out+="notice\tDirect Play uploads available\nnotice\tShared USB libraries and game mods available\n";
        nexus::Client usb;
        nexus::Status status{};
        if(R_SUCCEEDED(usb.Query(status)) && status.Available() && status.generation==gen && (status.reserved&nexus_mod::CompactCapability))
            out+="notice\tLarge USB mod indexes available\n";
    }
    if(!ticket_result.empty())out+="notice\tTicket cleanup: "+Display(ticket_result)+"\n";
    ArtworkPages artwork(id);
    out+="volume\tinstall-usb\t";out+=nexus::transfer::VolumeName(nexus::transfer::Use::InstallUsb);out+="\n";
    R_TRY(ns::Initialize());ON_SCOPE_EXIT(ns::Exit());
    std::vector<Game> games;R_TRY(ScanGames(p,games));R_TRY(ScanGameLocations(p,games));
    for(const auto& g:games){
        R_TRY(p->ShouldExitResult());std::vector<u8> icon;const auto name=Name(g.id,g.name,&icon);
        artwork.Add("g:"+Id(g.id),icon);
        if(nexus_mod::GameId(g.id)){
            mod_games.insert(g.id);
            struct stat mod{};
            if(stat(("sdmc:/switch/usbloader/mod-cache/"+Id(g.id)+".json").c_str(),&mod)==0&&S_ISREG(mod.st_mode))
                out+="notice\tUSB mod registered "+Id(g.id)+"\n";
            if(gen){
                std::set<std::string> paths;
                const auto links=LocalLinkedSourcePaths(g.id,paths);
                if(R_FAILED(links))paths.clear();
                const auto skipped=std::erase_if(paths,[](const auto& path){return !nexus::librarytext::Exact(path);});
                if(R_FAILED(links)||skipped)out+="notice\tIncomplete Direct Play file list for "+Id(g.id)+"\n";
                for(const auto& path:paths)out+="notice\tDirect Play source "+Id(g.id)+" "+path+"\n";
            }
        }
        bool located=false;
        for(size_t i=0;i<3;++i)if(g.size_known[i]&&g.installed_bytes[i]){
            located=true;
            const std::string key="game:"+std::to_string(i)+":"+Id(g.id);
            out+="game\t"+key+"\t"+name+"\t"+std::to_string(i)+"\t"+std::to_string(g.installed_bytes[i])+"\n";
            if(g.id!=0x05004e584d470000ULL)offered[key]={CleanupKind::Game,static_cast<Target>(i),g.id,i==2?gen:0,0,{},name,"Requested from the connected PC."_nx};
        }
        if(!located)out+="notice\tRegistered on HOME: "+Id(g.id)+" "+name+"\n";
        R_UNLESS(out.size()<=Limit,nexus::Invalid);
    }
    for(bool usb:{false,true}){
        if(usb&&!gen)continue;std::vector<nexusports::Port> ports;std::string detail;
        const auto rc=nexusports::Scan(p,usb,ports,detail);
        if(R_FAILED(rc)){
            R_TRY(p->ShouldExitResult());nexus::Log("pc-library-homebrew",rc,usb);
            char message[112];std::snprintf(message,sizeof(message),"notice\tHomebrew scan incomplete on %s (0x%08X).\n",usb?"USB":"SD",rc);
            out+=message;
            u64 current{};
            if(ports.empty()||R_FAILED(nexusfiles::VolumeGeneration(p,usb,current))||
               !std::all_of(ports.begin(),ports.end(),[current](const auto& port){return port.generation==current;}))continue;
        }
        for(const auto& port:ports){
            R_TRY(p->ShouldExitResult());
            if(!nexus::librarytext::Exact(port.nro)){
                out+="notice\tA homebrew path could not be read. Check the filename on the Switch.\n";
                continue; // No row, artwork key or removal index for an unreadable path.
            }
            const std::string storage=usb?"2":"0";const auto& path=port.nro;
            out+="port\t"+(port.application&&!path.empty()?Id(port.application):"-")+"\t"+Display(port.name)+"\t"+storage+"\t"+path+"\n";
            const auto index=std::to_string(nro_choices.size());
            char choice='0';
            if(port.generation&&!path.empty()){
                for(bool folder:{false,true}){
                    auto target=nexus::ports::NroRemovalTarget(path,folder);
                    if(target.empty())continue;
                    if(folder&&std::any_of(ports.begin(),ports.end(),[&](const auto& other){
                        return other.nro!=path&&!other.nro.empty()&&nexus::ports::Overlap(target,other.nro);
                    }))continue;
                    auto selected=std::make_shared<nexusports::Port>(port);
                    selected->roots={target};
                    offered_nros["nro:"+index+(folder?":folder":":file")]=std::move(selected);
                    choice=folder?'2':'1';
                }
            }
            nro_choices+=choice;
            std::vector<u8> icon;
            if(!path.empty()&&!artwork.stopped&&R_SUCCEEDED(nexusports::ReadIcon(port,icon)))
                artwork.Add("n:"+storage+":"+path,icon);
        }
    }
    out+="notice\tNRO removal options: "+nro_choices+"\n";
    TicketLibrary tickets;const auto tr=ScanTicketLibrary(p,tickets);
    if(!tickets.detail.empty())out+="notice\t"+Display(tickets.detail)+"\n";
    if(R_FAILED(tr)){nexus::Log("pc-library-tickets",tr);out+="notice\tTicket inventory unavailable\n";}
    else for(const auto& t:tickets.tickets){
        const auto key="ticket:"+Hex(&t.item.content,16);
        const char* use=t.use==TicketUse::Unused?"unused":t.use==TicketUse::InUse?"used":"uncertain";
        out+="ticket\t"+key+"\t"+Display(t.item.name)+"\t"+use+(t.use==TicketUse::Registered?"\tregistered\n":"\t0\n");
        if(t.use==TicketUse::Unused)offered[key]=t.item;
    }
    R_TRY(p->ShouldExitResult());R_UNLESS(out.size()<=Limit,nexus::Invalid);
    if(gen){nexus::Client usb;R_TRY(usb.Check(gen));}
    artwork.Flush();
    if(artwork.pages && R_SUCCEEDED(WriteLocal("NXICONHASH1\t"+id+"\n"+artwork.hashes,"sdmc:/switch/nexusmanager/pc-library/icons-index.tsv")))
        out+="notice\tArtwork page checksums available\n";
    if(artwork.pages)out+="notice\tGame and NRO artwork pages: "+std::to_string(artwork.pages)+"\n";
    R_UNLESS(out.size()<=Limit,nexus::Invalid);
    R_TRY(WriteLocal(out));artwork.PruneOlderPages();session=id;return 0;
}
bool IsModGame(u64 id){return !session.empty()&&mod_games.contains(id);}
bool StartPairedRemoval(std::string_view selector){
    // nonce/session/exported-game-key. No file paths or caller-selected title IDs.
    if(selector.size()<=66 || selector[32]!='/' || selector[65]!='/' || session.size()!=32 ||
       selector.substr(33,32)!=session)return false;
    auto key=selector.substr(66);
    if(!key.starts_with("game:"))return false;
    const auto found=offered.find(std::string(key));
    if(found==offered.end())return false;
    const auto& item=found->second;
    if(item.kind!=CleanupKind::Game || !item.application || item.application==0x05004e584d470000ULL ||
       (item.target!=Target::Sd && item.target!=Target::Internal && item.target!=Target::Usb) ||
       (item.target==Target::Usb && !item.generation))return false;
    return paired_removal.Start(selector.substr(0,32),item);
}
bool PairedRemovalBusy(){return paired_removal.Busy();}
std::string PairedRemovalStatus(std::string_view id){return paired_removal.Status(id);}
std::optional<CleanupItem> TakePairedRemoval(){return paired_removal.Take();}
void FinishPairedRemoval(std::string result){paired_removal.Finish(std::move(result));}
void CancelPendingRemoval(){paired_removal.CancelPending();}
static std::optional<Request> ReadRequest(std::string_view name){
    if(session.empty()||name.size()!=42||!name.starts_with("r-")||!name.ends_with(".request")||
       name.substr(2,32).find_first_not_of("0123456789abcdef")!=name.npos)return {};
    const auto path=std::string(Inbox)+"/"+std::string(name);
    FILE* f=fopen(path.c_str(),"rb");if(!f)return {};
    char buffer[257];const auto size=fread(buffer,1,sizeof(buffer),f);const bool ok=!ferror(f);fclose(f);
    if(!ok||!size||size>256)return {};
    const std::string text(buffer,size),prefix=session+"\t";
    if(!text.starts_with(prefix)||text.back()!='\n')return {};
    const auto key=text.substr(prefix.size(),text.size()-prefix.size()-1);
    if(auto nro=offered_nros.find(key);nro!=offered_nros.end()){
        CleanupItem label{};label.name=nro->second->name;label.target=nro->second->usb?Target::Usb:Target::Sd;
        return Request{path,std::move(label),nro->second};
    }
    auto item=offered.find(key);
    if(item==offered.end())return {};
    return Request{path,item->second};
}
std::vector<Request> Requests(){
    std::vector<Request> result;
    DIR* d=opendir(Inbox);if(!d)return result;ON_SCOPE_EXIT(closedir(d));
    while(auto* e=readdir(d)){
        if(auto r=ReadRequest(e->d_name))result.push_back(std::move(*r));
        if(result.size()==128)break;
    }
    return result;
}
std::optional<Request> ValidateWifiRequest(std::string_view name){return ReadRequest(name);}
void QueueWifiReview(Request request){std::scoped_lock lock(review_mutex);wifi_review=std::move(request);}
bool WifiReviewPending(){std::scoped_lock lock(review_mutex);return wifi_review.has_value();}
std::optional<Request> TakeWifiReview(){
    std::scoped_lock lock(review_mutex);auto request=std::move(wifi_review);wifi_review.reset();return request;
}
bool Consume(const Request& request){return unlink(request.filename.c_str())==0;}
}
