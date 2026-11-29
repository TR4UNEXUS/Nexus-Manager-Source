#include "nexus/pc_direct_play.hpp"
#include "nexus/direct_play_request.hpp"
#include "nexus/manager.hpp"
#include "nexus/usb_import.hpp"
#include "nexus/routing_backup.hpp"
#include "nexus/localize.hpp"
#include "nexus/nx_Client.hpp"
#include "ui/progress_box.hpp"
#include <sys/stat.h>
#include <cerrno>
#include <cstdio>
#include <cstring>

namespace sphaira::nexusapp {
namespace {
constexpr char Folder[]="/nexus/pc-import/v1/direct-play";
constexpr char Receipts[]="sdmc:/switch/nexusmanager/direct-play";
bool Missing(Result rc) {return rc==MAKERESULT(140,205) || rc==MAKERESULT(2,1);}
std::string RequestPath(const PcDirectPlay& item){return std::string(Folder)+"/"+item.name;}
bool Acknowledged(const PcDirectPlay& item) {
    if(item.revision.empty())return false;
    auto* file=fopen(item.receipt.c_str(),"rb");
    if(!file)return false;
    char revision[33]{};
    auto size=fread(revision,1,sizeof(revision),file);fclose(file);
    return size==32 && item.revision==std::string_view(revision,32);
}
}
Result ListPcDirectPlay(u64 generation,std::vector<PcDirectPlay>& out,const std::atomic_bool* cancel) {
    out.clear();nexus::Client usb;R_TRY(usb.Check(generation));
    std::vector<nexus::Entry> entries;
    auto rc=usb.List(generation,Folder,entries);if(Missing(rc))return 0;R_TRY(rc);
    std::array<u8,32> system{};std::string prefix;
    for(auto& entry:entries) {
        R_UNLESS(!cancel || !cancel->load(),nexus::Unavailable);
        std::string name(entry.name,strnlen(entry.name,sizeof(entry.name)));
        if(entry.directory || name.size()!=21 || !name.ends_with(".link"))continue;
        auto family=std::string_view(name).substr(0,16);
        if(!nexus::directplay::Hex(family))continue;
        PcDirectPlay item{generation};item.name=name;
        auto parsed=std::from_chars(family.data(),family.data()+16,item.family,16);
        if(parsed.ec!=std::errc{} || !item.family)continue;
        if(prefix.empty()) {
            R_TRY(UsbImportSystemIdentity(system));
            constexpr char digits[]="0123456789abcdef";
            prefix=std::string(Receipts)+"/";
            for(auto b:system){prefix+=digits[b>>4];prefix+=digits[b&15];}
        }
        item.receipt=prefix+"-"+std::string(family)+".ack";
        char head[nexus::directplay::HeaderSize];u64 got{};
        if(entry.size>=sizeof(head) && entry.size<=nexus::directplay::MaxBytes) {
            R_TRY(usb.Read(generation,RequestPath(item),0,head,sizeof(head),got));
            if(got==sizeof(head) && nexus::directplay::Header({head,sizeof(head)},family))
                item.revision.assign(head+23,32);
        }
        if(!Acknowledged(item))out.push_back(std::move(item));
    }
    return usb.Check(generation);
}
Result ImportPcDirectPlay(ui::ProgressBox* progress,const PcDirectPlay& item,std::string& detail) {
    detail="The PC import record could not be read. Choose Copy to USB again for this game."_nx;
    nexus::Client usb;R_TRY(usb.Check(item.generation));
    bool pending{},backup{};R_TRY(UsbImportPending(pending));R_TRY(MissingRoutingWithConsoleBackup(backup));
    if(pending || backup) {
        detail="Finish USB library recovery before importing this game."_nx;
        return nexus::Unavailable;
    }
    nexus::Info info{};auto path=RequestPath(item);
    R_TRY(usb.Stat(item.generation,path,info));
    R_UNLESS(!info.directory && info.size>=nexus::directplay::HeaderSize &&
        info.size<=nexus::directplay::MaxBytes,nexus::Invalid);
    std::string bytes(info.size,'\0');u64 got{};
    R_TRY(usb.Read(item.generation,path,0,bytes.data(),bytes.size(),got));
    nexus::directplay::Request request;
    R_UNLESS(got==bytes.size() && nexus::directplay::Parse(bytes,item.name.substr(0,16),request)
        && !item.revision.empty() && bytes.compare(23,32,item.revision)==0,nexus::Invalid);
    std::vector<std::string> paths;
    for(const auto& file:request.files) {
        R_TRY(progress->ShouldExitResult());
        detail="A copied game file is missing or its size has changed. Copy it to USB again."_nx + std::string("\n")+file.path;
        R_TRY(usb.Stat(item.generation,file.path,info));
        R_UNLESS(!info.directory && info.size==file.size,nexus::Invalid);
        paths.push_back(file.path);
    }
    R_TRY(LinkUsbPackages(progress,item.generation,paths,detail,item.family,true));
    R_TRY(usb.Check(item.generation));
    detail="The game was linked, but its import receipt could not be saved on the microSD card."_nx;
    for(auto* dir:{"sdmc:/switch","sdmc:/switch/nexusmanager",Receipts})
        R_UNLESS(mkdir(dir,0777)==0 || errno==EEXIST,nexus::Unavailable);
    auto* file=fopen(item.receipt.c_str(),"wb");R_UNLESS(file,nexus::Unavailable);
    auto count=fwrite(item.revision.data(),1,item.revision.size(),file);
    auto closed=fclose(file);R_UNLESS(count==32 && closed==0,nexus::Unavailable);
    detail=request.folder;return 0;
}
}
