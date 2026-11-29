// SPDX-License-Identifier: GPL-3.0-or-later
#include "nexus/index_workspace.hpp"
#include "defines.hpp"
#include <algorithm>
#include <cerrno>
#include <charconv>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace nexus {
namespace {
std::mutex index_writer;
constexpr auto CardRoot="sdmc:/switch/nexusmanager/game-index-work";
constexpr auto UsbRoot="/nexus/game-index/v1/.switch-work";
constexpr auto Prefix=".nxgi-work-";
constexpr auto NoSpace=MAKERESULT(2,39);
constexpr auto DiskFailure=MAKERESULT(Module_Libnx,LibnxError_BadInput);
bool Missing(Result rc){return rc==MAKERESULT(2,1)||rc==MAKERESULT(140,205);}
Result EnsureDir(Client& usb,u64 generation,const char* path) {
    Info stat{};Result rc=usb.Stat(generation,path,stat);
    if(Missing(rc)){auto create=usb.CreateDirectory(generation,path);rc=usb.Stat(generation,path,stat);if(R_FAILED(rc)&&R_FAILED(create))return create;}
    R_TRY(rc);return stat.directory?0:Invalid;
}
bool Number(std::string_view text,u64& number) {
    number=0;
    for(char c:text){if(c<'0'||(c>'9'&&c<'a')||c>'f')return false;number=(number<<4)+(c<='9'?c-'0':c-'a'+10);}
    return !text.empty();
}
bool WorkName(std::string_view n,u64& owner,unsigned& file) {
    if(!n.starts_with(Prefix))return false;
    n.remove_prefix(std::strlen(Prefix));u64 part{};
    if(n.size()!=31||n[16]!='-'||n[18]!='-'||n[17]<'0'||n[17]>'4'||n.substr(27)!=".tmp" ||
       !Number(n.substr(0,16),owner)||!owner||!Number(n.substr(19,8),part))return false;
    file=unsigned(n[17]-'0');return file!=4||part==0;
}
bool Dead(u64 owner,u64 me) {
    if(owner==me)return true; // The calling process holds index_writer.
    if(R_FAILED(pminfoInitialize()))return false;
    u64 program{};auto rc=pminfoGetProgramId(&program,owner);pminfoExit();
    return rc==MAKERESULT(15,1);
}


}
IndexWorkspace::IndexWorkspace(Client& u,u64 g,std::string path):usb(u),generation(g),final(std::move(path)),writer(index_writer,std::defer_lock){}
std::string IndexWorkspace::Temp(unsigned file,u64 part) const {
    char name[72]{};
    std::snprintf(name,sizeof(name),"/%s%016llx-%u-%08llx.tmp",Prefix,(unsigned long long)pid,file,(unsigned long long)part);
    return std::string(file<4&&scratch_sd?CardRoot:UsbRoot)+name;
}
Result IndexWorkspace::Recover(){
    // Only reclaim strictly named private work files belonging to a dead process.
    // A previously published .nxi and its game's original packages are outside this namespace.
    std::vector<Entry> entries;R_TRY(usb.List(generation,UsbRoot,entries));
    u64 owner{};unsigned file{};
    for(const auto&e:entries)if(!e.directory && WorkName(e.name,owner,file) && Dead(owner,pid)){
        const auto path=std::string(UsbRoot)+"/"+e.name;
        auto rc=usb.DeleteFileManagerEntry(generation,path,e.size,false,UsbRoot);
        if(R_FAILED(rc)&&!Missing(rc))return rc;
    }
    // A disconnect can interrupt an attempted rollback after its rename.
    // Restore a private review file to this exact final name only if empty.
    // Leave conflicting or still-live files intact.
    const auto review_prefix=".verify-"+final.substr(final.find_last_of('/')+1)+"-";
    for(const auto& e:entries){
        std::string_view name(e.name);
        if(e.directory || !name.starts_with(review_prefix))continue;
        name.remove_prefix(review_prefix.size());
        u64 clock_value{};
        if(name.size()!=33 || name[16]!='-' || !Number(name.substr(0,16),owner) ||
           !owner || !Number(name.substr(17,16),clock_value) || !Dead(owner,pid))continue;
        Info current{};
        const auto stat=usb.Stat(generation,final,current);
        if(R_SUCCEEDED(stat))break;
        if(!Missing(stat))return stat;
        const auto moved=usb.RenameNew(generation,std::string(UsbRoot)+"/"+e.name,final);
        if(R_SUCCEEDED(moved)){
            R_TRY(usb.Flush(generation));
        }else if(R_FAILED(usb.Stat(generation,final,current)))return moved;
        break;
    }
    if(DIR* dir=opendir(CardRoot)){
        Result rc=0;
        while(auto*e=readdir(dir))if(WorkName(e->d_name,owner,file)&&file<4&&Dead(owner,pid)){
            auto path=std::string(CardRoot)+"/"+e->d_name;struct stat st{};
            if(!stat(path.c_str(),&st)&&S_ISREG(st.st_mode)&&unlink(path.c_str())&&errno!=ENOENT){rc=DiskFailure;break;}
        }
        closedir(dir);R_TRY(rc);
    }
    return 0;
}
Result IndexWorkspace::Begin(u64 stored) {
    R_UNLESS(writer.try_lock(),Unavailable);
    R_TRY(svcGetProcessId(&pid,CUR_PROCESS_HANDLE));R_UNLESS(pid,Invalid);
    R_TRY(CheckUsbMutationAllowed());
    for(auto path:{"/nexus","/nexus/game-index","/nexus/game-index/v1",UsbRoot})R_TRY(EnsureDir(usb,generation,path));
    R_TRY(Recover());
    Space disk{};R_TRY(usb.GetSpace(generation,disk));usb_remaining=disk.free;
    if(R_SUCCEEDED(QueryPhysicalSd(disk)))sd_remaining=disk.free;
    // Prefer local SD reads for history lookups. Use the game drive for work
    // files when the card has little room; the actual sizes are data dependent.
    scratch_sd=sd_remaining && (sd_remaining>=stored || sd_remaining>=usb_remaining);
    if(scratch_sd){
        for(auto d:{"sdmc:/switch","sdmc:/switch/nexusmanager",CardRoot})
            if(mkdir(d,0777)&&errno!=EEXIST){scratch_sd=false;break;}
    }
    return 0;
}
Result IndexWorkspace::NewFile(unsigned file,const std::string& path) {
    const bool sd=file<4&&scratch_sd;
    if(sd){
        int fd=open(path.c_str(),O_CREAT|O_EXCL|O_RDWR,0600);
        if(fd<0){no_space=errno==ENOSPC;return DiskFailure;}
        close(fd);
    }else {
        Info stat{};auto rc=usb.Stat(generation,path,stat);
        if(!Missing(rc))return R_FAILED(rc)?rc:Invalid;
        R_TRY(usb.CreateFile(generation,path,0));
    }
    owned.push_back({path,sd});return 0;
}
Result IndexWorkspace::SD(bool write,unsigned file,u64 part,const std::string& path,u64 offset,void* data,size_t n){
    auto& slot=local[file];
    if(!slot.file||slot.segment!=part){
        if(slot.file && fclose(slot.file)){slot.file=nullptr;no_space=errno==ENOSPC;return DiskFailure;}
        slot.file=fopen(path.c_str(),"r+b");slot.segment=part;
        if(!slot.file)return DiskFailure;
    }
    if(fseek(slot.file,long(offset),SEEK_SET)){no_space=errno==ENOSPC;return DiskFailure;}
    auto count=write?fwrite(data,1,n,slot.file):fread(data,1,n,slot.file);
    if(count!=n){no_space=errno==ENOSPC;return DiskFailure;}
    return 0;
}
Result IndexWorkspace::Transfer(bool write,unsigned file,u64 offset,void* buffer,size_t n){
    R_UNLESS(writer.owns_lock() && file<lengths.size() && offset<=lengths[file] && n<=INT64_MAX-offset,Invalid);
    R_UNLESS(write||n<=lengths[file]-offset,Invalid);
    auto*p=static_cast<u8*>(buffer);const bool sd=file<4&&scratch_sd;
    // Scratch shards fit FAT32 microSD and keep all stdio seeks in signed 32-bit range.
    while(n){
        u64 part=file==4?0:offset/Segment,within=file==4?offset:offset%Segment;
        const auto amount=file==4?n:std::min<size_t>(n,Segment-within);
        const auto path=Temp(file,part);
        auto& available=sd?sd_remaining:usb_remaining;
        const u64 growth=write&&offset+amount>lengths[file]?offset+amount-lengths[file]:0;
        if(growth>available){no_space=true;return NoSpace;}
        if(write && !within && offset==lengths[file])R_TRY(NewFile(file,path));
        Result rc{};
        if(sd)rc=SD(write,file,part,path,within,p,amount);
        else if(write)rc=usb.Write(generation,path,within,p,amount);
        else{u64 actual{};rc=usb.Read(generation,path,within,p,amount,actual);if(R_SUCCEEDED(rc)&&actual!=amount)rc=Invalid;}
        if(R_FAILED(rc)){
            if(!sd&&write){
                Space now{};
                if(R_SUCCEEDED(usb.GetSpace(generation,now))){
                    no_space=now.free<growth;
                    if(!no_space && file==4 && offset+amount>Fat32MaxFile)
                        fat_limit=UsbReportsFat32(generation);
                }
            }
            return rc;
        }
        available-=growth;lengths[file]+=growth;p+=amount;offset+=amount;n-=amount;
    }
    return 0;
}
Result IndexWorkspace::Seal(u64 length){
    R_UNLESS(length && length==lengths[4],Invalid);
    R_TRY(usb.Flush(generation));
    Info info{};R_TRY(usb.Stat(generation,Temp(4,0),info));
    return !info.directory && info.size==length?0:Invalid;
}
Result IndexWorkspace::Publish(){
    R_TRY(usb.RenameNew(generation,Temp(4,0),final));published=true;
    R_TRY(usb.Flush(generation));durable=true;return 0;
}
Result IndexWorkspace::DiscardRejected(const IdentityCheck& identity){
    R_UNLESS(writer.owns_lock() && published && durable,Invalid);
    R_TRY(usb.Check(generation));
    bool matches=false;
    R_TRY(identity(final,false,matches));R_UNLESS(matches,Invalid);
    // Never unlink at the public name. Another writer can publish a valid
    // replacement there as soon as the invalid candidate has been set aside.
    const auto name=final.substr(final.find_last_of('/')+1);
    char unique[44]{};
    std::snprintf(unique,sizeof(unique),"-%016llx-%016llx",(unsigned long long)pid,
                  (unsigned long long)armGetSystemTick());
    const auto review=std::string(UsbRoot)+"/.verify-"+name+unique;
    R_TRY(usb.RenameNew(generation,final,review));
    matches=false;
    auto rc=identity(review,true,matches);
    if(R_SUCCEEDED(rc) && matches){
        rc=usb.DeleteFileManagerEntry(generation,review,lengths[4],false,UsbRoot);
        if(R_SUCCEEDED(rc))return usb.Flush(generation);
    }
    // Ownership could not be established or cleanup failed. Preserve the file.
    // If someone filled the public name, leave both files intact.
    const auto restored=usb.RenameNew(generation,review,final);
    if(R_FAILED(restored))Log("game-index-quarantine-retained",restored);
    else R_TRY(usb.Flush(generation));
    return R_FAILED(rc)?rc:Invalid;
}
IndexWorkspace::~IndexWorkspace(){
    for(auto& s:local)if(s.file)fclose(s.file);
    for(auto i=owned.rbegin();i!=owned.rend();++i){
        if(i->on_sd){if(unlink(i->path.c_str())&&errno!=ENOENT)Log("game-index-scratch-cleanup",DiskFailure);}
        else if(!published || i->path!=Temp(4,0)){
            Info info{};auto rc=usb.Stat(generation,i->path,info);
            if(R_SUCCEEDED(rc)&&!info.directory)rc=usb.DeleteFileManagerEntry(generation,i->path,info.size,false,UsbRoot);
            if(R_FAILED(rc)&&!Missing(rc))Log("game-index-temp-cleanup",rc);
        }
    }
}
}
