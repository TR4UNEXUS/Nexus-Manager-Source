#include "nexus/mod_contents.hpp"
#include "nexus/usb_mod_index.hpp"
#include "nexus/mods_core.hpp"
#include "nexus/nx_Client.hpp"
#include "nexus/lifecycle.hpp"
#include "ui/progress_box.hpp"
#include "defines.hpp"
#include "fs.hpp"
#include <algorithm>
#include <cstdio>

namespace sphaira::modcontents {
namespace {
using nexusapp::Item;
using namespace nexus::files;
bool Missing(Result rc){return rc==MAKERESULT(140,205)||rc==MAKERESULT(2,1);}
bool LeafName(std::string_view s){return !s.empty() && s.find('/')==s.npos && Canonical("/"+std::string(s));}

std::string Component(const Item& item){
    auto name=Fold(item.name);
    if(item.directory){
        if(name=="romfs")return "RomFS";
        if(name=="exefs")return "ExeFS";
        if(name=="cheats")return "Cheats";
    }else{
        if(name=="romfs.bin")return "RomFS image";
        if(name=="usb_romfs.idx")return "USB mod link";
        if(name=="usb_exefs.enabled")return "USB ExeFS marker";
    }
    return {};
}
bool SystemContent(const std::vector<Item>& children){
    return std::any_of(children.begin(),children.end(),[](const auto& e){
        auto n=Fold(e.name);return n=="flags"||n=="exefs.nsp"||n=="boot2.flag";
    });
}
std::string ModuleKind(bool usb,u64 generation,const Item& title,const std::vector<Item>& children,bool application_id){
    bool executable=false;
    const Item* metadata=nullptr;
    for(const auto& entry:children){
        if(entry.directory||entry.path!=Child(title.path,entry.name))continue;
        const auto name=Fold(entry.name);
        if(name=="exefs.nsp")executable=true;
        if(name=="toolbox.json"&&entry.size>0&&entry.size<=8192)metadata=&entry;
    }
    if(!executable)return "Folder";
    if(metadata){
        nexus::mods::Bytes bytes(metadata->size);
        u64 got=0;
        Result rc;
        if(usb){
            nexus::Client client;
            rc=client.Check(generation);
            if(R_SUCCEEDED(rc))rc=client.Read(generation,metadata->path,0,bytes.data(),bytes.size(),got);
        }else{
            fs::FsNativeSd sd;fs::File file;
            rc=sd.GetFsOpenResult();
            if(R_SUCCEEDED(rc))rc=sd.OpenFile(metadata->path,FsOpenMode_Read,&file);
            if(R_SUCCEEDED(rc))rc=file.Read(0,bytes.data(),bytes.size(),FsReadOption_None,&got);
        }
        if(R_SUCCEEDED(rc)&&got==bytes.size()){
            auto name=nexus::mods::ToolboxName(bytes,title.name);
            if(!name.empty())return "Sysmodule: "+name;
        }
    }
    return application_id?"Folder":"Sysmodule";
}
Result Alive(ui::ProgressBox* p){
    if(p)R_TRY(p->ShouldExitResult());
    R_UNLESS(nexus::lifecycle::CanPoll(),nexus::Unavailable);
    return 0;
}
// Use directory metadata only. The sorted inventory also binds a removal to
// the exact selection and medium the user reviewed, independent of enumeration order.
Result Measure(ui::ProgressBox* p,bool usb,u64 gen,const Item& item,Snapshot& snap){
    snap={};snap.root=item.path;
    std::vector<std::pair<Item,unsigned>> pending{{item,0}};
    u64 read_gen=usb?gen:0;
    for(size_t i=0;i<pending.size();++i){
        R_TRY(Alive(p));
        const auto [e,depth]=pending[i];
        R_UNLESS(depth<=MaxDepth&&Canonical(e.path)&&Within(e.path,item.path),nexus::Invalid);
        const u64 bytes=e.directory?0:e.size;
        R_UNLESS(bytes<=MaxBytes-snap.bytes,nexus::Invalid);
        snap.entries.push_back({e.path.substr(item.path.size()),bytes,e.directory});snap.bytes+=bytes;
        if(!e.directory)continue;
        std::vector<Item> children;R_TRY(nexusapp::ListFiles(usb,e.path,children,read_gen));
        R_UNLESS(children.size()<=MaxEntries-pending.size(),nexus::Invalid);
        for(auto& child:children){
            R_UNLESS(LeafName(child.name)&&child.path==Child(e.path,child.name),nexus::Invalid);
            pending.emplace_back(std::move(child),depth+1);
        }
    }
    std::sort(snap.entries.begin(),snap.entries.end(),[](const auto& a,const auto& b){return a.path<b.path;});
    return 0;
}
Result Volume(ui::ProgressBox* p,bool usb,std::optional<u64> pin,Listing& out){
    auto& state=out.state[usb];
    if(usb&&pin&&!*pin){state="offline";return 0;}
    u64 gen{};auto gen_rc=nexusfiles::VolumeGeneration(p,usb,gen);
    if(usb&&(!pin||!*pin)&&R_FAILED(gen_rc)){
        nexus::Client client;nexus::Status status{};
        if(R_SUCCEEDED(client.Query(status))&&!status.Available()){state="offline";return 0;}
    }
    if(usb){R_TRY(gen_rc);R_UNLESS(!pin||gen==*pin,nexus::Unavailable);}
    // SD can still be listed if its identity cannot be pinned for removal.
    if(R_FAILED(gen_rc))gen=0;
    u64 read_gen=usb?gen:0;std::vector<Item> top;
    auto rc=nexusapp::ListFiles(usb,Root,top,read_gen);
    if(Missing(rc)){state="missing";return 0;}R_TRY(rc);
    for(const auto& title:top){
        R_TRY(Alive(p));if(!LeafName(title.name))continue;
        auto add=[&](const Item& item,std::string kind,bool removable,const std::string& id){
            Row r{usb,item.directory,false,id,item.path,std::move(kind),{},0,gen};
            Snapshot snap;const auto measured=Measure(p,usb,gen,item,snap);
            if(R_SUCCEEDED(measured)){
                r.measured=true;r.bytes=snap.bytes;
                if(removable&&gen&&ValidSnapshot(snap))r.review=nexusfiles::ReviewIdentity(usb,gen,snap);
            }
            out.rows.push_back(std::move(r));
        };
        std::vector<Item> parts;
        const auto title_id=title.directory&&nexus::mods::Title(title.name)?Fold(title.name):std::string{};
        const bool program_folder=title.directory&&title.name.size()==16&&title.name.find_first_not_of("0123456789abcdefABCDEF")==title.name.npos;
        if(program_folder){
            const auto list=nexusapp::ListFiles(usb,title.path,parts,read_gen);
            if(R_FAILED(list)){out.rows.push_back({usb,true,false,title_id,title.path,"Unreadable folder"});continue;}
        }
        bool matched=false;
        if(!title_id.empty()&&!SystemContent(parts)){
            for(const auto& part:parts){
                if(!LeafName(part.name))continue;
                const auto kind=Component(part);if(kind.empty())continue;
                add(part,kind,true,title_id);matched=true;
            }
        }
        if(!matched)add(title,title.directory?ModuleKind(usb,gen,title,parts,!title_id.empty()):"File",false,title_id);
        R_UNLESS(out.rows.size()<=MaxEntries,nexus::Invalid);
    }
    R_TRY(Alive(p));
    if(usb){nexus::Client client;R_TRY(client.Check(gen));}
    state="ok";return 0;
}
}
Result Scan(ui::ProgressBox* p,std::optional<u64> pin,Listing& out){
    out={};
    for(bool usb:{false,true}){
        const size_t start=out.rows.size();const auto rc=Volume(p,usb,pin,out);
        if(R_FAILED(rc)){out.rows.resize(start);char code[16];snprintf(code,sizeof(code),"%08X",unsigned(rc));out.state[usb]=code;}
        R_TRY(Alive(p));
    }
    return 0;
}
std::string Encode(const Listing& list){
    std::string result="NXMOD1\n";
    for(bool usb:{false,true})result+=std::string("S\t")+(usb?"USB":"SD")+"\t"+list.state[usb]+"\n";
    for(const auto& r:list.rows){
        result+=std::string("E\t")+(r.usb?"USB":"SD")+"\t"+r.kind+"\t"+(r.measured?std::to_string(r.bytes):"-")+"\t"+r.title+"\t"+(r.review.empty()?"-":r.review)+"\t"+r.path+"\n";
    }
    return result;
}
Result Remove(ui::ProgressBox* p,const Row& row,std::string& detail){
    detail="The folder or drive changed. Refresh Mods and select it again."_nx;
    auto title_dir=Parent(row.path);
    R_UNLESS(Parent(title_dir)==Root && nexus::mods::Title(Leaf(title_dir)) && row.title==Fold(Leaf(title_dir)) &&
             !row.review.empty() && row.measured && row.generation && Canonical(row.path),nexus::Invalid);
    u64 gen{};R_TRY(nexusfiles::VolumeGeneration(p,row.usb,gen));R_UNLESS(gen==row.generation,nexus::Unavailable);
    u64 read_gen=row.usb?gen:0;std::vector<Item> parts;
    R_TRY(nexusapp::ListFiles(row.usb,title_dir,parts,read_gen));R_UNLESS(!SystemContent(parts),nexus::Invalid);
    const auto part=std::find_if(parts.begin(),parts.end(),[&](const auto& item){return item.path==row.path;});
    R_UNLESS(part!=parts.end()&&!Component(*part).empty()&&row.kind==Component(*part),nexus::Invalid);
    fs::FsNativeSd sd;R_TRY(sd.GetFsOpenResult());FsDirEntryType type{};
    auto pending=sd.GetEntryType("/switch/usbloader/mod-cache/pending.json",&type);
    if(!Missing(pending)){detail="Finish the pending USB mod recovery before deleting mods."_nx;return R_FAILED(pending)?pending:nexus::Unavailable;}
    if(row.usb&&row.kind=="RomFS"){
        const auto link=std::string(Root)+"/"+row.title+"/usb_romfs.idx";
        auto linked=sd.GetEntryType(link.c_str(),&type);
        if(!Missing(linked)){detail="Review and remove the SD USB mod link for this game before deleting its USB RomFS folder."_nx;return R_FAILED(linked)?linked:nexus::Unavailable;}
    }
    nexusfiles::DeletePlan plan;
    R_TRY(nexusfiles::PrepareDelete(p,{row.usb,gen,*part},plan,detail));
    detail="The mod files changed after the listing. Refresh Mods and review the new size."_nx;
    R_UNLESS(nexusfiles::ReviewIdentity(row.usb,gen,plan.snapshot)==row.review,nexus::Invalid);
    nexusfiles::Report report;const auto rc=nexusfiles::Delete(p,plan,report);detail=report.detail;return rc;
}
}

