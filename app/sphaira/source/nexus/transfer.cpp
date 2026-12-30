#include "nexus/localize.hpp"
#include "nexus/usb_readiness.hpp"
// SPDX-License-Identifier: GPL-3.0-or-later
#include "nexus/transfer.hpp"
#include "nexus/paired_activity.hpp"
#include "nexus/badge_format.hpp"
#include "nexus/network_socket_config.hpp"
#include "nexus/transfer_policy.hpp"
#include "nexus/transfer_activity.hpp"
#include "nexus/library_exchange.hpp"
#include "nexus/direct_upload.hpp"
#include "nexus/paired_network_explorer.hpp"
#include "nexus/pc_scan.hpp"
#include "nexus/mods.hpp"
#include "nexus/mod_contents.hpp"
#include "nexus/paired_files.hpp"
#include "nexus/paired_cleanup.hpp"
#include "nexus/manager_tools.hpp"
#include "nexus/lifecycle.hpp"
#include "nexus/nx_Client.hpp"
#include "ui/progress_box.hpp"
#include "app.hpp"
#include "haze_helper.hpp"
#include "ftpsrv_helper.hpp"
#include "utils/devoptab.hpp"
#include <dirent.h>
#include <haze.h>
#include <ftpsrv.h>
#include <ftpsrv_vfs.h>
#include <nx/vfs_nx.h>
#include <algorithm>
#include <atomic>
#include <map>
#include <mutex>
#include <memory>
#include <deque>
#include <cstring>
#include <cstdio>
#include <cerrno>
#include "nexus/wifi_link.hpp"
#include <arpa/inet.h>
#include <sys/socket.h>

namespace nexus::transfer {
namespace {
constexpr Result Bad=MAKERESULT(Module_Libnx,LibnxError_BadInput);
FsFileSystem storage{};bool fsOpen{},sockets{},network{},ftpOpen{},mtpOpen{},gamesMounted{},awake{},refreshAwake{};
std::atomic<Mode> mode{Mode::Off};
std::atomic_bool failed{};
thread_local bool pairedRemovalWorker{};
std::atomic<u64> pairedUsbGeneration{};
std::atomic<u64> sent{},received{},completed{};std::atomic<Result> lastError{};
std::string endpoint;std::mutex fsMutex,queueMutex;
std::shared_ptr<FtpStream> ftpStream;
u64 nextUploadId{};InstallJob activeUpload;
std::deque<InstallJob> jobs;bool prepared{},usbAvailable{};unsigned omitted{};
std::atomic_bool installBusy{},installFailed{};std::atomic<u64> installed{};
std::string startupMessage,usbProblem;
std::mutex modMutex;
std::map<std::string,sphaira::modcontents::Row> modReviews;
const char* pairedUsbProblem="USB-OFFLINE\n";
// libnx sends FS_MAX_PATH bytes, not strlen(path)+1. Never hand it a short
// string's c_str(), a string literal, or truncated/uninitialized storage.
template<class Call> Result SdPath(std::string_view name,Call call){
    R_UNLESS(!name.empty() && name.size()<FS_MAX_PATH && name.find('\0')==name.npos,Bad);
    char path[FS_MAX_PATH]{};std::memcpy(path,name.data(),name.size());return call(path);
}
Result StartupStep(const char* phase,const char* message,Result rc,u64 value=0){
    nexus::Log(phase,rc,value);if(R_FAILED(rc)){startupMessage=message;lastError=rc;}return rc;
}
struct Area;
struct File {Area* owner{};FsFile fs{};nexus::Client client;u64 generation{},activity_id{};Result activity_error{};s64 offset{},expected{-1};bool usb{},write{},error{},guide{};std::string path,text;std::shared_ptr<FtpStream> stream;};
struct Dir {Area* owner{};FsDir fs{};bool usb{},guide_pending{},guide_only{};std::vector<nexus::Entry> entries;size_t index{};std::string path;FsDirectoryEntry last{};};
struct Area {
const Use use;const u64 generation;
Area(Use purpose,u64 pin):use(purpose),generation(pin){}
std::string Guide()const{return InstallGuide(use,!Usb(use)||generation,usbProblem);}
std::map<std::string,s64> pending; // MTP declares a size before opening the object.
bool Path(const char* path,std::string& out,bool mut=false,bool dir=false){return lifecycle::CanPoll() && path && ResolveVolume(use,path,out,mut,dir);}
Result Type(const std::string& path,FsDirEntryType* type){
    if(IsInstallGuide(use,path)){*type=FsDirEntryType_File;return 0;}
    if(use==Use::InstallUsb&&!generation&&path==Base(use)){*type=FsDirEntryType_Dir;return 0;}
    if(!Usb(use))return SdPath(path,[&](const auto& p){return fsFsGetEntryType(&storage,p,type);});
    nexus::Client c;nexus::Info i{};R_TRY(c.Check(generation));R_TRY(c.Stat(generation,path,i));*type=i.directory?FsDirEntryType_Dir:FsDirEntryType_File;return 0;
}
Result Capacity(bool total,s64* out){
    if(use==Use::InstallUsb&&!generation){*out=0;return 0;}
    if(!Usb(use))return SdPath("/",[&](const auto& p){return total?fsFsGetTotalSpace(&storage,p,out):fsFsGetFreeSpace(&storage,p,out);});
    nexus::Client c;nexus::Space s{};R_TRY(c.GetSpace(generation,s));const auto n=total?s.total:s.free;R_UNLESS(n<=INT64_MAX,Bad);*out=n;return 0;
}
Result Missing(const std::string& p){
    // A failed lookup is NOT automatically evidence of absence. The USB owner
    // uses module 140 / description 205 for path-not-found; all other errors stop.
    FsDirEntryType t{};const auto rc=Type(p,&t);
    return rc==(Usb(use)?MAKERESULT(140,205):MAKERESULT(2,1))?0:R_FAILED(rc)?rc:MAKERESULT(2,2);
}
Result MakeDirectory(const std::string& p){if(!Usb(use))return SdPath(p,[&](const auto& path){return fsFsCreateDirectory(&storage,path);});nexus::Client c;return c.CreateDirectory(generation,p);}
Result Mk(const char* p){
    FsDirEntryType t{};auto rc=Type(p,&t);
    // These are fixed application folders, never user filenames or secrets.
    const auto phase=std::string(Usb(use)?"pc-usb-folder:":"pc-sd-folder:")+p;
    if(R_SUCCEEDED(rc) && t==FsDirEntryType_Dir){nexus::Log(phase.c_str(),0);return 0;}
    if(R_SUCCEEDED(rc))return StartupStep(phase.c_str(),"A file is blocking a required transfer folder. Existing files were kept. Check nexus.log for the folder name."_nx,MAKERESULT(2,2));
    if(rc!=(Usb(use)?MAKERESULT(140,205):MAKERESULT(2,1)))
        return StartupStep(phase.c_str(),"A transfer folder could not be read. Reopen the app and try again; check nexus.log if it repeats."_nx,rc);
    rc=MakeDirectory(p);
    return StartupStep(phase.c_str(),"A transfer folder could not be created. Check storage space and write access; see nexus.log for the folder name."_nx,rc);
}
Result Prepare(){
    // Keep a read-only instruction folder visible when USB is unavailable.
    if(use==Use::InstallUsb&&!generation)return 0;
    if(Usb(use)){nexus::Client c;R_TRY(c.Check(generation));}else R_UNLESS(fsOpen,Bad);
    if(use==Use::BrowseUsb)return 0;
    R_TRY(Mk("/switch"));R_TRY(Mk("/switch/nexusmanager"));
    if(use!=Use::SaveDownloads && use!=Use::SaveUploads)R_TRY(Mk(Root));
    return Mk(Base(use));
}
Result CreateInternal(const std::string& p,s64 size){
    R_UNLESS(size>=0 && size<=s64(1ULL<<40),Bad);
    if(use==Use::Requests)R_UNLESS(size<=256,Bad);
    R_UNLESS(!IsInstallGuide(use,p)&&(!Usb(use)||generation),Bad);
    if(Installing(use)){std::scoped_lock lock(queueMutex);R_UNLESS(!installFailed && jobs.size()+pending.size()<32,Bad);}
    s64 space{};R_TRY(Capacity(false,&space));
    R_UNLESS(space>size && space-size>=16*1024*1024,Bad);
    R_TRY(Missing(p));R_TRY(Missing(p+".partial"));
    if(Usb(use)){nexus::Client c;return c.CreateFile(generation,p+".partial",size);}
    return SdPath(p+".partial",[&](const auto& path){return fsFsCreateFile(&storage,path,size,FsCreateOption_BigFile);});
}
Result Create(const std::string& path,s64 size){
    const auto rc=CreateInternal(path,size);
    if(R_FAILED(rc))ReceiveError(path,rc);
    return rc;
}
void ReceiveError(const std::string& path,Result rc){
    const auto message=rc==MAKERESULT(2,2)
        ?"A package or unfinished upload with this name already exists. Use a new filename: "_nx
        :"Cannot receive this file. Check free space and the connection: "_nx;
    activity::Get().Failure(std::string(message)+activity::Name(path),rc);
    nexus::Log("pc-upload-create",rc,static_cast<u64>(use));
}
Result StreamFree(Target target,s64* free){
    if(target!=Target::Internal)return Capacity(false,free);
    R_TRY(ncmInitialize());
    ON_SCOPE_EXIT(ncmExit());
    Space space{};R_TRY(QueryDestination(target,space));
    R_UNLESS(space.free<=INT64_MAX,Bad);*free=s64(space.free);return 0;
}
Result ReceiveStream(const std::string& path,File** output,Target target,s64 expected=-1,std::string title={},std::vector<u8> icon={}){
    *output=nullptr;
    R_UNLESS(Installing(use)&&ValidTarget(target)&&((target==Target::Usb)==Usb(use))&&!IsInstallGuide(use,path),Bad);
    if(Usb(use)){nexus::Client c;R_TRY(c.Check(generation));}
    s64 space{};R_TRY(StreamFree(target,&space));R_UNLESS(space>=16*1024*1024,Bad);
    std::scoped_lock lock(queueMutex);
    // The FTP event loop is shared by clients. A second producer must not
    // block that loop while the first installer is waiting for its next bytes.
    if(ftpStream||installFailed||!jobs.empty()){
        activity::Get().Failure("Install busy. Set your FTP app to one simultaneous upload."_nx,Bad);return Bad;
    }
    auto f=std::make_unique<File>();f->owner=this;f->path=path;f->write=true;
    f->usb=Usb(use);f->generation=generation;f->stream=std::make_shared<FtpStream>();
    f->expected=expected;
    f->activity_id=activity::Get().Open(title.empty()?path:title,TargetName(target),expected);
    activity::Get().Event("Streaming directly to "_nx+std::string(TargetName(target))+"; no package copy is saved."_nx);
    ftpStream=f->stream;
    jobs.push_back({f->usb,f->generation,expected>0?u64(expected):0,path,f->stream,0,std::move(title),std::move(icon),target});
    *output=f.release();return 0;
}
Result ReceiveFtp(const std::string& requested,File** output){
    // MTP CreateFile also holds fsMutex. Serialize the existence checks and
    // candidate creation across FTP views; USB CreateFile itself can truncate.
    std::scoped_lock lock(fsMutex);
    *output=nullptr;
    Result rc=Bad;
    const unsigned attempts=Installing(use)?100:1;
    for(unsigned attempt=0;attempt<attempts;++attempt){
        const auto candidate=RetryUploadPath(requested,attempt);
        if(candidate.empty()){rc=Bad;break;}
        rc=CreateInternal(candidate,0);
        if(rc==MAKERESULT(2,2))continue;
        if(R_FAILED(rc))break;
        if(attempt){
            activity::Get().Event("Existing upload kept. Receiving as: "_nx+activity::Name(candidate));
            nexus::Log("pc-upload-name-retry",0,attempt);
        }
        rc=Open(candidate,true,-1,output);
        if(R_FAILED(rc)){
            activity::Get().Failure("Could not open the new upload: "_nx+activity::Name(candidate),rc);
            nexus::Log("pc-upload-open",rc,static_cast<u64>(use));
        }
        return rc;
    }
    ReceiveError(requested,rc);
    return rc;
}
Result Open(const std::string& path,bool write,s64 expected,File** output){
    auto f=std::make_unique<File>();f->owner=this;f->path=path;f->write=write;f->expected=expected;
    if(IsInstallGuide(use,path)){R_UNLESS(!write,Bad);f->guide=true;f->text=Guide();*output=f.release();return 0;}
    f->usb=Usb(use);f->generation=generation;
    const auto name=write?path+".partial":path;
    if(f->usb){nexus::Info i{};R_TRY(f->client.Check(f->generation));R_TRY(f->client.Stat(f->generation,name,i));R_UNLESS(!i.directory,Bad);}
    else R_TRY(SdPath(name,[&](const auto& p){return fsFsOpenFile(&storage,p,write?FsOpenMode_Write|FsOpenMode_Append:FsOpenMode_Read,&f->fs);}));
    if(write)f->activity_id=activity::Get().Open(path,f->usb?"USB":"SD",expected);
    *output=f.release();return 0;
}
Result Size(File* f,s64* size){
    R_UNLESS(f && f->owner==this,Bad);if(f->guide){*size=f->text.size();return 0;}if(!f->usb)return fsFileGetSize(&f->fs,size);
    nexus::Info i{};R_TRY(f->client.Stat(f->generation,f->path+(f->write?".partial":""),i));R_UNLESS(!i.directory && i.size<=INT64_MAX,Bad);*size=i.size;return 0;
}
Result Write(File* f,s64 off,const void* buf,u64 size){
    if(!lifecycle::CanPoll()){if(f)f->error=true;return Bad;}
    if(!f || f->owner!=this || !f->write)return Bad;
    if(!CanWrite(f->offset,f->expected,off,size,f->error)){f->error=true;return Bad;}
    if(use==Use::Requests&&(u64(off)>256||size>256-u64(off))){f->error=true;return Bad;}
    if(u64(off)>1ULL<<40 || size>(1ULL<<40)-u64(off)){f->error=true;return Bad;}
    if(f->stream){
        const auto rc=f->stream->Write(buf,off,size);
        if(R_FAILED(rc)){f->error=true;f->activity_error=rc;lastError=rc;return rc;}
        f->offset+=size;received+=size;activity::Get().Bytes(f->activity_id,size,-1);return 0;
    }
    auto rc=f->usb?f->client.Write(f->generation,f->path+".partial",off,buf,size):fsFileWrite(&f->fs,off,buf,size,FsWriteOption_None);
    if(R_FAILED(rc)){f->error=true;f->activity_error=rc;lastError=rc;return rc;}
    f->offset+=size;received+=size;activity::Get().Bytes(f->activity_id,size,f->expected);return 0;
}
Result Read(File* f,s64 off,void* buf,u64 size,u64* done){
    R_UNLESS(lifecycle::CanPoll(),Bad);
    R_UNLESS(f && f->owner==this && !f->write && off>=0,Bad);
    s64 length{};R_TRY(Size(f,&length));R_UNLESS(off<=length,Bad);size=std::min<u64>(size,length-off);*done=0;
    if(f->guide){if(size)std::memcpy(buf,f->text.data()+off,size);*done=size;return 0;}
    auto rc=f->usb?(size?f->client.Read(f->generation,f->path,off,buf,size,*done):Result(0)):fsFileRead(&f->fs,off,buf,size,FsReadOption_None,done);
    if(R_SUCCEEDED(rc))sent+=*done;else lastError=rc;
    return rc;
}
Result Close(File* f,bool complete){
    if(!f)return 0;
    R_UNLESS(f->owner==this,Bad);
    if(f->guide){delete f;return 0;}
    if(f->stream){
        const bool clean=complete&&!f->error&&lifecycle::CanPoll()&&(f->expected<0||f->expected==f->offset);
        f->stream->EndInput(clean);
        // 226 means the installer finished, not merely that TCP reached EOF.
        const auto rc=clean?f->stream->WaitResult():FtpStream::Aborted;
        activity::Get().CloseStream(f->activity_id,clean,rc);
        if(R_SUCCEEDED(rc))++completed;else {lastError=rc;installFailed=true;}
        {std::scoped_lock lock(queueMutex);if(ftpStream==f->stream)ftpStream.reset();}
        delete f;return rc;
    }
    Result rc=0;bool published=false,queued=false,activity_closed=false;
    if(f->write&&complete)activity::Get().Saving(f->activity_id);
    if(f->write){rc=f->usb?f->client.Flush(f->generation):fsFileFlush(&f->fs);if(R_FAILED(rc))f->error=true;}
    if(!f->usb)fsFileClose(&f->fs);
    if(f->write && CanPublish(f->offset,f->expected,complete,f->error) && lifecycle::CanPoll()){
        // Rename never replaces a completed file. Aborted transfers retain .partial.
        rc=Missing(f->path);
        if(R_SUCCEEDED(rc))rc=f->usb?f->client.RenameNew(f->generation,f->path+".partial",f->path):SdPath(f->path+".partial",[&](const auto& from){return SdPath(f->path,[&](const auto& to){return fsFsRenameFile(&storage,from,to);});});
        if(R_SUCCEEDED(rc))rc=f->usb?f->client.Flush(f->generation):fsFsCommit(&storage);
        if(R_SUCCEEDED(rc)){
            ++completed;
            if(Installing(use)){
                std::scoped_lock lock(queueMutex);
                if(jobs.size()>=32 || !f->offset)rc=Bad;
                else {jobs.push_back({f->usb,f->generation,u64(f->offset),f->path,{},++nextUploadId,{},{},f->usb?Target::Usb:Target::Sd});queued=true;}
                // Publish the upload event before the UI can take this job.
                activity::Get().Close(f->activity_id,R_SUCCEEDED(rc),queued,rc);activity_closed=true;
            }
            published=R_SUCCEEDED(rc);
        }
    }else if(f->write && complete)rc=Bad;
    if(R_FAILED(rc))lastError=rc;
    if(f->write&&!activity_closed)activity::Get().Close(f->activity_id,published,queued,f->activity_error?f->activity_error:rc);
    delete f;return rc;
}
Result OpenDir(const std::string& path,Dir** out){
    auto d=std::make_unique<Dir>();d->owner=this;d->usb=Usb(use);d->path=path;
    d->guide_pending=Installing(use)&&path==Base(use);
    if(use==Use::InstallUsb&&!generation){R_UNLESS(d->guide_pending,Bad);d->guide_only=true;*out=d.release();return 0;}
    if(d->usb){nexus::Client c;R_TRY(c.List(generation,path,d->entries));}
    else R_TRY(SdPath(path,[&](const auto& p){return fsFsOpenDirectory(&storage,p,FsDirOpenMode_ReadDirs|FsDirOpenMode_ReadFiles,&d->fs);}));
    *out=d.release();return 0;
}
Result ReadDir(Dir* d,s64* count,FsDirectoryEntry* entry){
    R_UNLESS(d && d->owner==this && lifecycle::CanPoll(),Bad);*count=0;
    if(d->guide_pending){d->guide_pending=false;*entry={};std::snprintf(entry->name,sizeof(entry->name),"%s",InstallGuideName);entry->type=FsDirEntryType_File;entry->file_size=Guide().size();*count=1;return 0;}
    if(d->guide_only)return 0;
    for(;;){
        if(d->usb){nexus::Client c;R_TRY(c.Check(generation));if(d->index==d->entries.size())return 0;
            const auto& e=d->entries[d->index++];*entry={};std::snprintf(entry->name,sizeof(entry->name),"%s",e.name);entry->type=e.directory?FsDirEntryType_Dir:FsDirEntryType_File;entry->file_size=e.size;*count=1;}
        else R_TRY(fsDirRead(&d->fs,count,1,entry));
        if(!*count)return 0;
        if(Installing(use)&&!std::strcmp(entry->name,InstallGuideName))continue;
        std::string resolved;auto relative=use==Use::BrowseUsb?(d->path=="/"?std::string{}:d->path):d->path.substr(std::strlen(Base(use)));relative+="/";relative+=entry->name;
        if(ResolveFor(use,relative,resolved,false,entry->type==FsDirEntryType_Dir))return 0;
    }
}
void CloseDir(Dir* d){if(d){if(!d->usb&&!d->guide_only)fsDirClose(&d->fs);delete d;}}
};
class Proxy final:public haze::FileSystemProxyImpl,public Area {
public:
    Proxy(Use purpose,u64 pin=0):Area(purpose,pin){}
    bool Path(const char* p,std::string& out,bool mut=false,bool dir=false){
        // libhaze::FileSystemProxy strips one leading slash. FTP does not.
        // Restore it only at this MTP boundary; the common policy still checks
        // the exact storage name, traversal, extension and immutable target.
        if(!p || !*p)return false;
        const auto path=p[0]=='/'?std::string(p):std::string("/")+p;
        const bool ok=Area::Path(path.c_str(),out,mut,dir);
        if(!ok)nexus::Log("pc-mtp-path-rejected",Bad,static_cast<u64>(use));
        return ok;
    }
    const char* GetName()const override{return VolumeName(use);}
    const char* GetDisplayName()const override{return VolumeName(use);}
    bool IsReadOnly()override{return use==Use::SaveDownloads||use==Use::Library||use==Use::BrowseUsb||(Usb(use)&&!generation);}
    Result GetTotalSpace(const char*,s64* out)override{return Capacity(true,out);}
    Result GetFreeSpace(const char*,s64* out)override{return Capacity(false,out);}
    Result GetEntryType(const char* p,haze::FileAttrType* out)override{
        std::string name;R_UNLESS(Path(p,name),Bad);FsDirEntryType type{};R_TRY(Type(name,&type));
        *out=type==FsDirEntryType_Dir?haze::FileAttrType_DIR:haze::FileAttrType_FILE;return 0;
    }
    Result CreateFile(const char* p,s64 size)override{
        std::scoped_lock lock(fsMutex);std::string name;R_UNLESS(Path(p,name,true),Bad);
        R_UNLESS(pending.size()<64,Bad);R_TRY(Create(name,size));pending[name]=size;return 0;
    }
    Result DeleteFile(const char*)override{return Bad;} // PC cannot delete existing exports.
    Result RenameFile(const char*,const char*)override{return Bad;}
    Result OpenFile(const char* p,haze::FileOpenMode m,haze::File* out)override{
        std::scoped_lock lock(fsMutex);std::string name;bool write=m==haze::FileOpenMode_WRITE;
        R_UNLESS(Path(p,name,write),Bad);s64 size=-1;
        if(write){auto it=pending.find(name);R_UNLESS(it!=pending.end(),Bad);size=it->second;pending.erase(it);}
        File* f{};R_TRY(Open(name,write,size,&f));out->impl=f;return 0;
    }
    Result GetFileSize(haze::File* f,s64* out)override{return Size(static_cast<File*>(f->impl),out);}
    Result SetFileSize(haze::File* f,s64 n)override{
        auto* file=static_cast<File*>(f->impl);R_UNLESS(file && file->write && file->offset==0 && n>=0 && n<=s64(1ULL<<40),Bad);
        if(use==Use::Requests)R_UNLESS(n<=256,Bad);
        s64 space{};R_TRY(Capacity(false,&space));
        s64 current{};R_TRY(Size(file,&current));
        R_UNLESS(n<=current || (space>n-current && space-(n-current)>=16*1024*1024),Bad);
        // USB writes extend the staged file. Never truncate/recreate it here.
        if(file->usb){R_UNLESS(n>=current,Bad);}else R_TRY(fsFileSetSize(&file->fs,n));file->expected=n;return 0;
    }
    Result ReadFile(haze::File* f,s64 off,void* b,u64 n,u64* done)override{return Read(static_cast<File*>(f->impl),off,b,n,done);}
    Result WriteFile(haze::File* f,s64 off,const void* b,u64 n)override{return Write(static_cast<File*>(f->impl),off,b,n);}
    void CloseFile(haze::File* f)override{Close(static_cast<File*>(f->impl),false);f->impl=nullptr;}
    Result FinishFile(haze::File* f)override{auto* file=static_cast<File*>(f->impl);f->impl=nullptr;return Close(file,true);}
    Result CreateDirectory(const char* p)override{std::string name;R_UNLESS(Path(p,name,true,true),Bad);return MakeDirectory(name);}
    Result DeleteDirectoryRecursively(const char*)override{return Bad;}
    Result RenameDirectory(const char*,const char*)override{return Bad;}
    Result OpenDirectory(const char* p,haze::Dir* out)override{
        std::string name;R_UNLESS(Path(p,name,false,true),Bad);Dir* d{};R_TRY(OpenDir(name,&d));out->impl=d;return 0;
    }
    Result ReadDirectory(haze::Dir* d,s64* count,size_t max,haze::DirEntry* entries)override{
        *count=0;auto e=std::make_unique<FsDirectoryEntry>();
        while(size_t(*count)<max){s64 n{};R_TRY(ReadDir(static_cast<Dir*>(d->impl),&n,e.get()));if(!n)break;
            if(IsPartial(e->name))continue;
            std::snprintf(entries[*count].name,sizeof(entries[*count].name),"%s",e->name);++*count;
        }return 0;
    }
    Result GetDirectoryEntryCount(haze::Dir* d,s64* out)override{
        Dir* scan{};R_TRY(OpenDir(static_cast<Dir*>(d->impl)->path,&scan));
        *out=0;auto e=std::make_unique<FsDirectoryEntry>();Result rc=0;
        while(lifecycle::CanPoll()){s64 n{};rc=ReadDir(scan,&n,e.get());if(R_FAILED(rc)||!n)break;if(!IsPartial(e->name))++*out;}
        CloseDir(scan);return lifecycle::CanPoll()?rc:Bad;
    }
    void CloseDirectory(haze::Dir* d)override{CloseDir(static_cast<Dir*>(d->impl));d->impl=nullptr;}
};
std::vector<std::shared_ptr<Proxy>> areas;
std::vector<VfsNxCustomPath> FtpExtensions();
}
Mode Active(){return mode.load();}
bool LibraryStorageAvailable(){
    return mode.load()==(pairedRemovalWorker ? Mode::PairedWifi : Mode::Off);
}
std::string StartupMessage(){return (startupMessage.empty()?"PC transfer could not start. Reopen the app and try again."_nx:startupMessage)+std::string("\n\nNo installation was started. Details: switch/nexusmanager/nexus.log"_nx);}
std::string SharedFolder(){return usbAvailable?"PC: 1 - Install to SD / 2 - Install to USB. Read START HERE inside each folder."_nx:"USB install is unavailable. Open START HERE in 2 - Install to USB for help."_nx;}
bool TakeInstall(InstallJob& job){std::scoped_lock lock(queueMutex);if(mode==Mode::Off || installBusy || installFailed || jobs.empty() || !lifecycle::CanPoll())return false;job=jobs.front();jobs.pop_front();activeUpload=job;installBusy=true;activity::Get().BeginInstall(job.display_name.empty()?job.path:job.display_name,TargetName(job.destination));if(job.stream)activity::Get().Streaming();return true;}
// Called only after the installer has closed its source and confirmed every
// content-meta entry succeeded. No directory sweep or retained-job recovery.
Result RemoveInstalledUpload(const InstallJob& job){
    std::scoped_lock fs_lock(fsMutex);std::scoped_lock queue_lock(queueMutex);
    R_UNLESS(installBusy&&lifecycle::CanPoll()&&job.upload_id&&job.upload_id==activeUpload.upload_id&&
        !job.stream&&job.path==activeUpload.path&&job.size==activeUpload.size&&job.size&&
        job.usb==activeUpload.usb&&job.generation==activeUpload.generation&&TemporaryInstallPath(job.path),Bad);
    if(job.usb){
        nexus::Client c;R_TRY(c.DeleteInstallTemporary(job.generation,job.path,job.size));
        activeUpload.upload_id=0;R_TRY(c.Flush(job.generation));
        nexus::Info info{};const auto rc=c.Stat(job.generation,job.path,info);
        return rc==MAKERESULT(140,205)?0:R_FAILED(rc)?rc:Bad;
    }
    R_UNLESS(fsOpen,Bad);FsFile file{};
    R_TRY(SdPath(job.path,[&](const auto& path){return fsFsOpenFile(&storage,path,FsOpenMode_Read,&file);}));
    s64 size{};const auto rc=fsFileGetSize(&file,&size);fsFileClose(&file);R_TRY(rc);
    R_UNLESS(size>0&&u64(size)==job.size,Bad);
    R_TRY(SdPath(job.path,[&](const auto& path){return fsFsDeleteFile(&storage,path);}));
    activeUpload.upload_id=0;R_TRY(fsFsCommit(&storage));
    FsDirEntryType type{};const auto missing=SdPath(job.path,[&](const auto& path){return fsFsGetEntryType(&storage,path,&type);});
    return missing==MAKERESULT(2,1)?0:R_FAILED(missing)?missing:Bad;
}
void FinishInstall(Result rc){std::scoped_lock lock(queueMutex);activeUpload={};activity::Get().FinishInstall(rc);installBusy=false;if(mode!=Mode::Off)refreshAwake=true;if(R_FAILED(rc)){lastError=rc;installFailed=true;}else ++installed;}
void Stop(){
    nexus::wifi::StopAcceptingTransfers();
    // Wake blocked producers/consumers BEFORE joining the FTP worker.
    {std::scoped_lock lock(queueMutex);activeUpload={};if(ftpStream)ftpStream->Cancel();for(auto& job:jobs)if(job.stream)job.stream->Cancel();}
    nexus::wifi::CloseLibrary();
    sphaira::nexusapp::exchange::CancelPendingRemoval();
    directupload::links.CancelPending();
    pairedcleanup::Reset();
    sphaira::devoptab::ClearPairedNetwork();
    sphaira::nexusmanager::ResetSaveReceipt();
    if(ftpOpen)sphaira::ftpsrv::Exit();
    if(mtpOpen)sphaira::libhaze::Exit();
    ftpOpen=mtpOpen=false;
    // Join both protocol workers before dropping filesystem/catalogue owners.
    areas.clear();prepared=usbAvailable=false;
    if(gamesMounted)sphaira::devoptab::UmountNeworkDevice("games:/");
    gamesMounted=false;
    {std::scoped_lock lock(fsMutex);if(fsOpen){auto rc=fsFsCommit(&storage);if(R_FAILED(rc))lastError=rc;fsFsClose(&storage);}fsOpen=false;}
    if(network)nifmExit();
    network=false;
    if(sockets)socketExit();
    sockets=false;
    if(awake)sphaira::App::SetAutoSleepDisabled(false);
    awake=refreshAwake=false;
    if(mode!=Mode::Off)nexus::Log("manager-transfer-stop",lastError.load());
    {std::scoped_lock lock(queueMutex);jobs.clear();ftpStream.reset();}endpoint.clear();mode=Mode::Off;
    wifi::activity::Current().Reset();
    activity::Get().Stop();
}
Result RunPairedGameRemoval(sphaira::ui::ProgressBox* p, const sphaira::nexusapp::CleanupItem& item, std::string& status){
    namespace app=sphaira::nexusapp;
    status="CANCELLED";
    R_UNLESS(mode==Mode::PairedWifi && app::exchange::PairedRemovalBusy() && lifecycle::CanPoll(),nexus::Unavailable);
    // The single paired request worker now serves only status polls until FinishPairedRemoval.
    // Give only this local worker access to the inventory and its post-delete refresh.
    pairedRemovalWorker=true;
    ON_SCOPE_EXIT(pairedRemovalWorker=false);
    const u64 generation=pairedUsbGeneration.load();
    app::GameRemovalPlan plan;
    app::GameRemovalReport report;
    auto rc=app::PreviewGameRemoval(p,item,plan);
    if(R_SUCCEEDED(rc))rc=app::ApplyGameRemoval(p,plan,report);
    if(R_SUCCEEDED(rc)&&!report.complete)rc=nexus::Invalid;
    if(R_SUCCEEDED(rc)||report.started){
        const auto refresh=LibraryStorageAvailable()&&lifecycle::CanPoll()
            ? app::exchange::PrepareConnection(p,generation,report.ticket_detail) : nexus::Unavailable;
        if(R_SUCCEEDED(rc))status=R_SUCCEEDED(refresh)?"DONE":"DONE-RECONNECT";
    }
    if(R_FAILED(rc)){
        char result[48]{};
        std::snprintf(result,sizeof(result),"%s %08X",report.started?"STOPPED":"FAILED",unsigned(rc));
        status=result;
    }
    nexus::Log("pc-paired-game-delete",rc,item.application);
    return rc;
}
Result PairedNetwork(sphaira::ui::ProgressBox* p,const std::string& request,u64 generation,std::string& detail){
    R_UNLESS(mode==Mode::PairedWifi && directupload::links.Busy() && lifecycle::CanPoll(),Bad);
    pairedRemovalWorker=true;ON_SCOPE_EXIT(pairedRemovalWorker=false);
    // A PC scan submits one job per title. Expire destructive selections as
    // soon as a batch begins, but rebuild the entire catalogue only once.
    if(request.compare(32,9,"|NASPLAN|")==0)sphaira::nexusapp::exchange::InvalidateConnection();
    const auto rc=sphaira::devoptab::RunNetworkExplorer(p,request,generation,detail);
    if(R_SUCCEEDED(rc) && request.size()>41 && request.compare(32,9,"|NASLINK|")==0){
        const auto refresh=sphaira::nexusapp::exchange::PrepareConnection(p,generation);
        if(R_FAILED(refresh))nexus::Log("pc-network-link-library-refresh",refresh);
    }
    return rc;
}
Result PairedSave(sphaira::ui::ProgressBox* p,const std::string& request,std::string& detail){
    R_UNLESS(mode==Mode::PairedWifi&&directupload::links.Busy()&&lifecycle::CanPoll(),Bad);
    pairedRemovalWorker=true;ON_SCOPE_EXIT(pairedRemovalWorker=false);
    return sphaira::nexusmanager::RunSaveRequest(p,request,detail);
}
Result PairedCleanup(sphaira::ui::ProgressBox* p,const std::string& nonce,bool scan,std::string& detail){
    R_UNLESS(mode==Mode::PairedWifi&&directupload::links.Busy()&&lifecycle::CanPoll(),Bad);
    pairedRemovalWorker=true;ON_SCOPE_EXIT(pairedRemovalWorker=false);
    return pairedcleanup::Run(p,nonce,scan,detail);
}
Result PasteFiles(sphaira::ui::ProgressBox* p,const std::string& spec,std::string& detail){
    R_UNLESS(mode==Mode::PairedWifi && directupload::links.Busy() && lifecycle::CanPoll(),Bad);
    pairedRemovalWorker=true;ON_SCOPE_EXIT(pairedRemovalWorker=false);
    return sphaira::nexusfiles::PasteFromPc(p,spec,detail);
}
Result RemoveBrowserItem(sphaira::ui::ProgressBox* p,const std::string& spec,std::string& detail){
    R_UNLESS(mode==Mode::PairedWifi && directupload::links.Busy() && lifecycle::CanPoll(),Bad);
    pairedRemovalWorker=true;ON_SCOPE_EXIT(pairedRemovalWorker=false);
    return sphaira::nexusfiles::RemoveFromPc(p,spec,detail);
}
Result RemoveListedMod(sphaira::ui::ProgressBox* p,const std::string& review,std::string& detail){
    R_UNLESS(mode==Mode::PairedWifi && directupload::links.Busy() && lifecycle::CanPoll(),Bad);
    sphaira::modcontents::Row row;
    {
        std::scoped_lock lock(modMutex);
        auto it=modReviews.find(review);
        R_UNLESS(it!=modReviews.end(),Bad);
        row=it->second;
        modReviews.erase(it);
    }
    pairedRemovalWorker=true;ON_SCOPE_EXIT(pairedRemovalWorker=false);
    return sphaira::modcontents::Remove(p,row,detail);
}
Result RegisterUploadedMod(sphaira::ui::ProgressBox* p,const std::string& folder,u64 family,u64 gen,std::string& detail){
    R_UNLESS(mode==Mode::PairedWifi && directupload::links.Busy() && gen && gen==pairedUsbGeneration.load() && lifecycle::CanPoll(),Bad);
    pairedRemovalWorker=true;ON_SCOPE_EXIT(pairedRemovalWorker=false);
    std::vector<mods::Candidate> found;u64 drive{};
    R_TRY(mods::Find(p,folder,found,drive,detail));
    R_UNLESS(drive==gen,nexus::Unavailable);
    for(const auto& mod:found){
        u64 id{};if(!mods::Title(mod.id,&id)||id!=family)continue;
        mods::Plan plan;R_TRY(mods::Review(p,mod,mod.exefs,gen,plan,detail));
        R_TRY(mods::Install(p,plan,gen,detail));
        const auto refresh=sphaira::nexusapp::exchange::PrepareConnection(p,gen);
        if(R_FAILED(refresh))nexus::Log("pc-mod-library-refresh",refresh,family);
        return 0;
    }
    detail="No game mod was found in the uploaded folder."_nx;return nexus::Invalid;
}
Result LinkUploadedFolder(sphaira::ui::ProgressBox* p,const std::string& folder,u64 family,u64 gen,std::string& detail){
    R_UNLESS(mode==Mode::PairedWifi&&directupload::links.Busy()&&gen&&gen==pairedUsbGeneration.load()&&lifecycle::CanPoll(),Bad);
    pairedRemovalWorker=true;ON_SCOPE_EXIT(pairedRemovalWorker=false);
    const auto rc=sphaira::nexusapp::LinkUsbPackageFolder(p,gen,folder,detail,family,true);
    if(R_SUCCEEDED(rc)){
        const auto refresh=sphaira::nexusapp::exchange::PrepareConnection(p,gen);
        if(R_FAILED(refresh))nexus::Log("pc-direct-play-library-refresh",refresh,family);
    }
    return rc;
}
Result PrepareSession(sphaira::ui::ProgressBox* p,SessionView view){
    const bool share_library=view!=SessionView::Files;
    pairedUsbProblem="USB-OFFLINE\n";
    startupMessage.clear();nexus::Log("pc-D10-sphaira-prepare-begin",0);
    R_TRY(StartupStep("pc-prepare-state","Close the current transfer or installation first. Use full-memory mode, not Album."_nx,p && mode==Mode::Off && !installBusy && !sphaira::App::IsApplet()?0:Bad));
    Stop();{std::scoped_lock lock(modMutex);modReviews.clear();}
    wifi::activity::Current().Reset();
    activity::Get().Start("Preparing PC transfer"_nx);omitted=0;failed=false;lastError=0;usbProblem.clear();
    auto run=[&]()->Result{
        R_TRY(p->ShouldExitResult());R_UNLESS(lifecycle::CanPoll(),Bad);
        nexus::Space sd{};R_TRY(StartupStep("pc-sd-capacity","The physical SD card could not be checked. Reopen the app in full-memory mode and check that the SD is available."_nx,nexus::QueryPhysicalSd(sd)));
        R_TRY(StartupStep("pc-sd-open","The SD card could not be opened for PC transfer. Reopen the app and try again."_nx,fsOpenSdCardFileSystem(&storage)));fsOpen=true;
        u64 usbPin{};nexus::Client c;nexus::Status status{};
        // Capabilities uses the NCM service session. It must be opened here,
        // before the installed-game browser lazily opens its own service refs.
        const auto ncm_result=ncmInitialize();
        if(R_FAILED(ncm_result)){usbProblem="The content service could not be opened. Close and reopen Nexus Manager."_nx;nexus::Log("pc-usb-ncm-open",ncm_result);}
        else {
            const auto firmware=nexus::CheckUsbFirmware();
            const auto mutation=R_SUCCEEDED(firmware)?nexus::CheckUsbMutationAllowed():firmware;
            const auto queried=R_SUCCEEDED(mutation)?nexus::AwaitUsbDestination(c,0,status):mutation;
            pairedUsbProblem=R_FAILED(firmware)?"USB-FIRMWARE\n":R_FAILED(mutation)?"USB-WRITE-LOCK\n":"USB-OFFLINE\n";
            if(R_FAILED(firmware))usbProblem="Compatible Nexus USB firmware could not be detected. Start the console with your Nexus firmware."_nx;
            else if(R_FAILED(mutation))usbProblem="USB library recovery is pending. Finish the recovery in Help & recovery first."_nx;
            else if(R_FAILED(queried)||!status.Available())usbProblem="The USB drive is not mounted and ready. Check its cable, power and connection."_nx;
            else usbPin=status.generation;
            nexus::Log("pc-usb-install-ready",usbPin?0:R_FAILED(queried)?queried:nexus::Unavailable,usbPin);
            ncmExit();
        }
        if(view!=SessionView::Paired){
            R_TRY(StartupStep("pc-games-mount","Installed-game exports could not be opened."_nx,sphaira::devoptab::MountGameAll()));gamesMounted=true;
            auto* games=opendir("games:/");
            R_TRY(StartupStep("pc-games-open","Installed games could not be read. Reopen Manager and check nexus.log."_nx,games?0:Bad));
            size_t count{};while(auto* entry=readdir(games)){
                if(std::strcmp(entry->d_name,".") && std::strcmp(entry->d_name,".."))++count;
                if(R_FAILED(p->ShouldExitResult())){closedir(games);return Bad;}
            }
            closedir(games);nexus::Log("pc-sphaira-games-listed",0,count);
        }
        if(view==SessionView::Library)R_TRY(sphaira::nexusapp::exchange::SaveModContents(p,usbPin));
        const auto inventory=share_library?sphaira::nexusapp::exchange::PrepareConnection(p,usbPin):nexus::Unavailable;
        if(share_library)R_TRY(StartupStep("pc-library-publish","The Switch library could not be read. Check the storage connection and try again."_nx,inventory));
        for(auto purpose:{Use::FilesUsb,Use::InstallSd,Use::InstallUsb,Use::SaveDownloads,Use::SaveUploads,Use::BrowseUsb,Use::PortsSd,Use::PortsUsb,Use::Library,Use::Requests}){
            R_TRY(p->ShouldExitResult());R_UNLESS(lifecycle::CanPoll(),Bad);p->SetTitle(VolumeName(purpose));
            if(view==SessionView::Paired&&purpose==Use::FilesUsb)continue;
            if(!share_library&&(purpose==Use::BrowseUsb||purpose==Use::PortsSd||purpose==Use::PortsUsb||purpose==Use::Library||purpose==Use::Requests))continue;
            if(R_FAILED(inventory)&&(purpose==Use::Library||purpose==Use::Requests))continue;
            const bool usb=Usb(purpose);if(usb && !usbPin && purpose!=Use::InstallUsb)continue;
            auto area=std::make_shared<Proxy>(purpose,usb?usbPin:0);
            // A paired install consumes a stream. It does not need a writable package cache directory.
            Result rc=view==SessionView::Paired&&Installing(purpose)?0:area->Prepare();
            nexus::Log("pc-volume-ready",rc,static_cast<u64>(purpose));
            if(R_FAILED(rc)){
                nexus::Log("pc-volume-unavailable",rc,static_cast<u64>(purpose));++omitted;
                // A missing optional USB/export view must not break SD transfer.
                if(!usb)return rc;
                if(purpose==Use::InstallUsb){usbProblem="The USB install folder could not be prepared. Check free space and write access, then reconnect."_nx;areas.push_back(std::make_shared<Proxy>(purpose,0));}
                startupMessage.clear();lastError=0;
                continue;
            }
            if(purpose==Use::InstallUsb)usbAvailable=usbPin!=0;
            areas.push_back(std::move(area));
        }
        R_TRY(p->ShouldExitResult());R_UNLESS(lifecycle::CanPoll() && !areas.empty(),Bad);return 0;
    };
    auto rc=run();nexus::Log("pc-prepare-complete",rc,areas.size());if(R_FAILED(rc)){lastError=rc;Stop();return rc;}prepared=true;return 0;
}
Result Start(Mode next){
    R_TRY(StartupStep("pc-start-state","The transfer session is no longer ready. Keep Nexus Manager open and try connecting again."_nx,mode==Mode::Off && prepared && !areas.empty() && !installBusy && (next==Mode::Cable || next==Mode::Ftp || next==Mode::PairedWifi) && lifecycle::CanPoll() && !sphaira::App::IsApplet()?0:Bad));
    failed=false;installFailed=false;installed=sent=received=completed=0;lastError=0;
    auto init=[&]()->Result{
        if(next==Mode::PairedWifi){
            pairedUsbGeneration=0;
            for(const auto& area:areas)if(area->use==Use::InstallUsb)pairedUsbGeneration=area->generation;
            endpoint="Paired PC over Wi-Fi"_nx;return 0;
        }
        if(next==Mode::Cable){
            haze::FsEntries entries;
            for(auto& a:areas)entries.push_back(a);
            R_TRY(StartupStep("pc-mtp-sphaira-init","USB cable sharing could not start. Disconnect other USB-transfer apps, reopen Manager and use a data cable directly to the PC."_nx,sphaira::libhaze::Init(&entries)?0:Bad));mtpOpen=true;
        }else{
            const auto defaults=*socketGetDefaultInitConfig();
            const auto tuned=network::TransferSocketConfig(defaults);
            auto socket_result=socketInitialize(&tuned);
            const bool fallback=socket_result==MAKERESULT(Module_Libnx,LibnxError_OutOfMemory)||socket_result==MAKERESULT(Module_Kernel,KernelError_OutOfMemory);
            if(fallback){nexus::Log("pc-ftp-sockets-memory-fallback",socket_result);socket_result=socketInitialize(&defaults);}
            R_TRY(StartupStep("pc-ftp-sockets","Network sockets could not be opened. Close other transfer apps and reopen Manager."_nx,socket_result));sockets=true;
            nexus::Log("pc-ftp-socket-pool",0,network::SocketTransferMemorySize(fallback?defaults:tuned));
            R_TRY(StartupStep("pc-ftp-network","The Switch network service could not be opened. Reopen Manager and try again."_nx,nifmInitialize(NifmServiceType_User)));network=true;
            u32 ip{};R_TRY(StartupStep("pc-ftp-address","No network address is available. Connect the Switch and PC to the same trusted network, then try again."_nx,nifmGetCurrentIpAddress(&ip)));
            R_TRY(StartupStep("pc-ftp-address-ready","The Switch is not connected to a network. Connect it before starting FTP."_nx,ip?0:Bad));
            char address[INET_ADDRSTRLEN]{};R_UNLESS(inet_ntop(AF_INET,&ip,address,sizeof(address)),Bad);
            endpoint=std::string("ftp://")+address+":5000";
            auto extensions=FtpExtensions();
            R_TRY(StartupStep("pc-ftp-sphaira-init","Sphaira FTP could not start. Reopen Manager and try again."_nx,sphaira::ftpsrv::Init(&extensions)?0:Bad));ftpOpen=true;
        }return 0;
    };
    auto rc=init();if(R_FAILED(rc)){lastError=rc;activity::Get().Failure("Connection could not start"_nx,rc);Stop();return rc;}
    mode=next;if(next==Mode::PairedWifi)nexus::wifi::SetServing(true);
    else{sphaira::App::SetAutoSleepDisabled(true);awake=refreshAwake=true;}
    activity::Get().Connect(next==Mode::Cable?"USB cable / MTP - open Nintendo Switch on your PC"_nx:next==Mode::PairedWifi?endpoint:endpoint+" - Anonymous login"_nx);
    if(!usbAvailable)activity::Get().Event("USB install unavailable. SD installs are ready."_nx);
    nexus::Log(next==Mode::Cable?"manager-transfer-mtp-start":"manager-transfer-ftp-start",0);return 0;
}
void Poll(){
    PollInstall();if(mode==Mode::Cable && !haze::IsRunning())failed=true;
    if(mode==Mode::Ftp && !sphaira::ftpsrv::IsRunning()){lastError=Bad;nexus::Log("pc-ftp-stopped",Bad);failed=true;}
    if(mode!=Mode::Off && (!lifecycle::CanPoll() || failed.load()))Stop();
    // The foreground policy owns sleep across progress and transfer lifetimes.
    if(mode!=Mode::Off && refreshAwake){sphaira::App::SetAutoSleepDisabled(true);refreshAwake=false;}
}
std::string Status(){
    if(mode==Mode::Off)return failed?"Connection stopped\nCheck your connection and try again.\nIncomplete uploads stay unfinished; existing files are kept."_nx:"Ready when you are\nChoose USB cable or Wi-Fi above to connect your PC.\nNo connection is running in the background."_nx;
    if(mode==Mode::PairedWifi)return "Your paired PC can browse this library and send games or ports. Press B to disconnect."_nx;
    std::string s=mode==Mode::Cable?"USB cable is ready\nConnect directly to your PC, then open Nintendo Switch in its file browser."_nx:endpoint+"\nChoose Anonymous in your FTP app. No login details to enter.\nTrusted network only: anyone on it can access your SD files."_nx;
    return std::string("PC transfer - "_nx)+(usbAvailable?"SD and USB installs ready"_nx:"SD ready / USB install unavailable"_nx)+"\n"+s+"\nUploaded: "_nx+std::to_string(completed.load())+"    Installed: "+std::to_string(installed.load())+"    Received: "+std::to_string(received.load()/1048576)+" MiB"+(installFailed?"\nInstall queue paused. Your uploaded packages are kept."_nx:"\nUploads install automatically. Wait for the Switch to finish."_nx)+(lastError.load()?"\nA file failed. Check space/connection; partial uploads are not installed."_nx:"");
}
}

// Sphaira owns FTP routing, sdmc:/ and games:/. Only the Nexus firmware,
// verified install staging and confirmed-save-import bridges live here.
namespace nexus::transfer {
namespace {
const char* FtpName(Use use){
    return VolumeName(use);
}
Area* Route(const char* path,std::string& name,bool write=false,bool directory=false){
    if(!path)return nullptr;
    std::string_view p(path);if(p.starts_with('/'))p.remove_prefix(1);
    for(auto& a:areas){const auto prefix=std::string(FtpName(a->use))+":";
        if(!p.starts_with(prefix) || (p.size()>prefix.size() && p[prefix.size()]!='/'))continue;
        const auto mapped=std::string("/")+VolumeName(a->use)+std::string(p.substr(prefix.size()));
        if(a->Area::Path(mapped.c_str(),name,write,directory))return a.get();
    }
    return nullptr;
}
static int ftp_result(Result rc){if(R_SUCCEEDED(rc))return 0;errno=EIO;return -1;}
int bridge_open(void* user,const char* p,FtpVfsOpenMode m){
    auto& f=*static_cast<File**>(user);f=nullptr;std::string name;auto* a=Route(p,name,m!=FtpVfsOpenMode_READ);if(!a || m==FtpVfsOpenMode_APPEND){errno=EACCES;return -1;}
    if(m==FtpVfsOpenMode_WRITE){
        if(!Installing(a->use))return ftp_result(a->ReceiveFtp(name,&f));
        const auto rc=a->ReceiveStream(name,&f,Usb(a->use)?Target::Usb:Target::Sd);
        if(R_FAILED(rc))activity::Get().Failure("Cannot start stream install. Check destination and use one upload at a time."_nx,rc);
        return ftp_result(rc);
    }
    if(Installing(a->use)&&!IsInstallGuide(a->use,name)){errno=ENOENT;return -1;}
    return ftp_result(a->Open(name,false,-1,&f));
}
int bridge_read(void* user,void* b,size_t n){auto file=*static_cast<File**>(user);u64 done{};if(!file || ftp_result(file->owner->Read(file,file->offset,b,n,&done)))return -1;file->offset+=done;return done;}
int bridge_write(void* user,const void* b,size_t n){auto file=*static_cast<File**>(user);return !file || ftp_result(file->owner->Write(file,file->offset,b,n))?-1:int(n);}
int bridge_seek(void* user,const void*,size_t,size_t off){auto file=*static_cast<File**>(user);if(!file || file->write || off>INT64_MAX){errno=EACCES;return -1;}file->offset=off;return 0;}
int bridge_finish(void* user){auto& f=*static_cast<File**>(user);auto* file=f;f=nullptr;return file?ftp_result(file->owner->Close(file,true)):0;}
int bridge_close(void* user){auto& f=*static_cast<File**>(user);auto* file=f;f=nullptr;return file?ftp_result(file->owner->Close(file,false)):0;}
int bridge_isfile_open(void* user){return *static_cast<File**>(user)!=nullptr;}
int bridge_opendir(void* user,const char* p){
    auto& d=*static_cast<Dir**>(user);d=nullptr;
    std::string name;auto* a=Route(p,name,false,true);if(!a){errno=EACCES;return -1;}
    if(Installing(a->use)){
        // FTP destinations are virtual sinks. Retained packages must not cause
        // overwrite prompts. They remain accessible through File manager.
        d=new Dir{};d->owner=a;d->usb=Usb(a->use);d->path=name;d->guide_only=d->guide_pending=true;return 0;
    }
    return ftp_result(a->OpenDir(name,&d));
}
const char* bridge_readdir(void* user,void*){
    auto dir=*static_cast<Dir**>(user);if(!dir || !nexus::lifecycle::CanPoll())return nullptr;
    s64 n{};if(ftp_result(dir->owner->ReadDir(dir,&n,&dir->last)) || !n)return nullptr;
    return dir->last.name;
}
int bridge_dirlstat(void* user,const void*,const char*,struct stat* st){const auto dir=*static_cast<Dir**>(user);if(!dir)return -1;const auto& e=dir->last;std::memset(st,0,sizeof(*st));st->st_mode=(e.type==FsDirEntryType_Dir?S_IFDIR|0555:S_IFREG|0444);st->st_nlink=1;st->st_size=e.file_size;return 0;}
int bridge_closedir(void* user){auto& d=*static_cast<Dir**>(user);if(d)d->owner->CloseDir(d);d=nullptr;return 0;}
int bridge_isdir_open(void* user){return *static_cast<Dir**>(user)!=nullptr;}
int bridge_stat(const char* p,struct stat* st){std::memset(st,0,sizeof(*st));st->st_nlink=1;
    std::string name;auto* a=Route(p,name);if(!a){errno=EACCES;return -1;}
    if(Installing(a->use)&&name!=Base(a->use)&&!IsInstallGuide(a->use,name)){errno=ENOENT;return -1;}
    FsDirEntryType t{};if(ftp_result(a->Type(name,&t)))return -1;st->st_mode=t==FsDirEntryType_Dir?S_IFDIR|0755:S_IFREG|0444;
    if(t==FsDirEntryType_File){File* f{};if(ftp_result(a->Open(name,false,-1,&f)))return -1;s64 n{};auto rc=a->Size(f,&n);a->Close(f,false);if(ftp_result(rc))return -1;st->st_size=n;}return 0;}
int bridge_mkdir(const char* p){std::string name;auto* a=Route(p,name,true,true);if(!a){errno=EACCES;return -1;}return ftp_result(a->MakeDirectory(name));}
int bridge_denied(const char*){errno=EACCES;return -1;}
int bridge_rename(const char*,const char*){errno=EACCES;return -1;}
// The paired channel can call only these six named areas. No SD root or system volumes.
bool PairedTransfer(std::string_view op,std::string_view relative,uint64_t size,const wifi::Read& read,const wifi::Send& send){
    namespace exchange=sphaira::nexusapp::exchange;
    if(op=="REMOVESTATUS" && !size){
        auto status=exchange::PairedRemovalStatus(relative)+"\n";
        return send(status.data(),status.size());
    }
    if(op=="NASANSWER" && !size && mode==Mode::PairedWifi && lifecycle::CanPoll() && directupload::links.Busy())
        return pcscan::mailbox.Answer(relative) && send("OK\n",3);
    if(op=="DIRECTSTATUS"){
        if(!size && mode==Mode::PairedWifi && lifecycle::CanPoll()){
            auto query=pcscan::mailbox.Status(relative);
            if(!query.empty()){query+='\n';return send(query.data(),query.size());}
        }
        return directupload::Transfer(op,relative,size,0,read,send);
    }
    const bool usb_game=op=="GAME" || op=="GAMECARD";
    const bool sd_game=op=="GAMESDCARD";
    const bool internal_game=op=="GAMEUSERCARD";
    const bool game=usb_game || sd_game || internal_game;
    const auto target=internal_game?Target::Internal:sd_game?Target::Sd:Target::Usb;
    if(exchange::PairedRemovalBusy()||exchange::WifiReviewPending()||directupload::links.Busy()){
        if(game||op=="NASPLAN"||op=="CLEANSCAN"||op=="CLEANAPPLY")return send("BUSY\n",5);
        return false;
    }
    if(op=="NASCAPS" && size==0 && mode==Mode::PairedWifi && lifecycle::CanPoll() && sphaira::devoptab::PairedNetworkAvailable())
    {
        const std::string_view caps=sphaira::devoptab::PairedNetworkSdAvailable()?
            "NASDIR2 SDNET1 NASCONVERT PCSCAN1\n":"NASDIR2 NASCONVERT PCSCAN1\n";
        return send(caps.data(),caps.size());
    }
    if(op=="NASPLAN"){
        if(mode!=Mode::PairedWifi || !lifecycle::CanPoll() || !sphaira::devoptab::PairedNetworkAvailable() ||
           !size || size>pcscan::MaxPlan || relative.size()!=32 ||
           relative.find_first_not_of("0123456789abcdef")!=relative.npos)return false;
        directupload::Link job{};
        job.network_job=true;job.generation=pairedUsbGeneration.load();
        job.folder=std::string(relative)+"|NASPLAN|";
        auto pos=job.folder.size();job.folder.resize(pos+size);
        if(!send("READY\n",6))return false;
        while(pos<job.folder.size()){
            const int got=read(job.folder.data()+pos,job.folder.size()-pos);
            if(got<=0 || size_t(got)>job.folder.size()-pos || !lifecycle::CanPoll())return false;
            pos+=got;
        }
        std::scoped_lock lock(queueMutex);
        if(mode!=Mode::PairedWifi || installBusy || ftpStream || !jobs.empty() || !directupload::links.Start(relative,job))
            return send("BUSY\n",5);
        return send("ACCEPTED\n",9);
    }
    if(op=="NASROOTS" || op=="NASDIR2" || op=="NASDIR" || op=="NASSCAN" || op=="NASCONVERT" || op=="NASLINK" || op=="NASFINISH" || op=="NASRESULT"){
        if(size || mode!=Mode::PairedWifi || !lifecycle::CanPoll())return false;
        if(!sphaira::devoptab::PairedNetworkAvailable())return send("UNSUPPORTED\n",12);
        const auto nonce=relative.substr(0,32);
        if(nonce.size()!=32 || nonce.find_first_not_of("0123456789abcdef")!=nonce.npos || relative.size()>740)return false;
        if(op=="NASRESULT"){
            if(relative!=nonce)return false;
            auto data=sphaira::devoptab::NetworkReport(nonce);
            if(data.empty())return false;
            auto header="DATA "+std::to_string(data.size())+"\n";
            return send(header.data(),header.size()) && send(data.data(),data.size());
        }
        if((op=="NASROOTS" || op=="NASFINISH") ? relative!=nonce : relative.size()<34 || relative[32]!='|')return false;
        std::scoped_lock lock(queueMutex);
        if(installBusy||ftpStream||!jobs.empty())return send("BUSY\n",5);
        directupload::Link job{};
        job.network_job=true;job.network_read=op!="NASLINK" && op!="NASCONVERT";job.generation=pairedUsbGeneration.load();
        job.folder=std::string(nonce)+"|"+std::string(op)+"|"+std::string(relative.size()>32?relative.substr(33):std::string_view{});
        return directupload::links.Start(nonce,job) && send("ACCEPTED\n",9);
    }
    if(op=="SAVERESULT" || op=="SAVEFILES" || op=="SAVESCAN" || op=="SAVEOPTIONS" || op=="SAVEBACK" || op=="SAVERESTORE"){
        if(size || mode!=Mode::PairedWifi || !lifecycle::CanPoll() || relative.size()<32 || relative.size()>220)return false;
        const auto nonce=relative.substr(0,32);
        if(nonce.find_first_not_of("0123456789abcdef")!=nonce.npos)return false;
        if(op=="SAVERESULT"){
            unsigned page{};
            if(relative!=nonce){
                if(relative.size()<34 || relative.size()>36 || relative[32]!='/')return false;
                for(char c:relative.substr(33)){
                    if(c<'0'||c>'9')return false;
                    page=page*10+static_cast<unsigned>(c-'0');
                }
            }
            auto result=sphaira::nexusmanager::SaveReceipt(nonce,page);
            if(result.empty())return false;
            auto header="DATA "+std::to_string(result.size())+"\n";
            return send(header.data(),header.size()) && send(result.data(),result.size());
        }
        if((op=="SAVESCAN" && relative.size()!=32) || (op!="SAVESCAN" && (relative.size()<=33 || relative[32]!='|')))return false;
        std::scoped_lock lock(queueMutex);
        if(installBusy||ftpStream||!jobs.empty())return send("BUSY\n",5);
        directupload::Link job{};job.folder=std::string(nonce)+"|"+std::string(op)+std::string(relative.substr(32));
        job.save_job=true;job.save_read=op=="SAVESCAN"||op=="SAVEOPTIONS"||op=="SAVEFILES";
        return directupload::links.Start(nonce,std::move(job)) && send("ACCEPTED\n",9);
    }
    if(op=="CLEANSCAN"||op=="CLEANLIST"||op=="CLEANAPPLY"||op=="CLEANRESULT"){
        if(mode!=Mode::PairedWifi||!lifecycle::CanPoll())return false;
        {std::scoped_lock lock(queueMutex);if(installBusy||ftpStream||!jobs.empty())return send("BUSY\n",5);}
        return pairedcleanup::Request(op,relative,size,read,send);
    }
    if(op=="BROWSESD"||op=="BROWSEUSB"||op=="FILEPUT"||op=="FILEDIR"||op=="FILEPASTE"||op=="FILEREVIEW"||op=="FILEREMOVE"){
        if(mode!=Mode::PairedWifi||!lifecycle::CanPoll())return false;
        {std::scoped_lock lock(queueMutex);if(installBusy||ftpStream||!jobs.empty())return send("BUSY\n",5);}
        if(op=="FILEPASTE"||op=="FILEREMOVE"){
            if(size||relative.size()<34||relative[32]!='|')return false;
            return directupload::links.Start(relative.substr(0,32),{std::string(relative.substr(33)),0,0,false,false,op=="FILEPASTE",op=="FILEREMOVE"}) && send("ACCEPTED\n",9);
        }
        pairedRemovalWorker=true;ON_SCOPE_EXIT(pairedRemovalWorker=false);
        return sphaira::nexusfiles::BrowserRequest(op,relative,size,read,send);
    }
    if(op=="MODLIST" || op=="MODREMOVE"){
        if(mode!=Mode::PairedWifi || size || !lifecycle::CanPoll())return false;
        {std::scoped_lock lock(queueMutex);if(installBusy||!jobs.empty()||ftpStream)return send("BUSY\n",5);}
        if(op=="MODREMOVE"){
            if(relative.size()!=97||relative[64]!='/')return false;
            const auto review=std::string(relative.substr(0,64));
            std::scoped_lock lock(modMutex);
            return modReviews.contains(review)&&directupload::links.Start(relative.substr(65),{review,0,0,false,true})&&send("ACCEPTED\n",9);
        }
        if(!relative.empty())return false;
        pairedRemovalWorker=true;ON_SCOPE_EXIT(pairedRemovalWorker=false);
        sphaira::modcontents::Listing list;
        if(R_FAILED(sphaira::modcontents::Scan(nullptr,pairedUsbGeneration.load(),list)))return false;
        auto body=sphaira::modcontents::Encode(list);
        if(body.size()>8*1024*1024)return false;
        {std::scoped_lock lock(modMutex);modReviews.clear();for(const auto& row:list.rows)if(!row.review.empty())modReviews.emplace(row.review,row);}
        auto header="DATA "+std::to_string(body.size())+"\n";
        return send(header.data(),header.size())&&send(body.data(),body.size());
    }
    if(op=="DIRECTFILE"||op=="DIRECTLINK"||op=="MODFILE"||op=="MODAPPLY"||op=="INDEXFILE"){
        if(mode!=Mode::PairedWifi)return false;
        {std::scoped_lock lock(queueMutex);if(installBusy||!jobs.empty()||ftpStream)return send("BUSY\n",5);}
        return directupload::Transfer(op,relative,size,pairedUsbGeneration.load(),read,send);
    }
    if(op=="REMOVEGAME"){
        if(size||mode!=Mode::PairedWifi)return false;
        bool installing;
        {
            std::scoped_lock lock(queueMutex);
            installing=installBusy||!jobs.empty()||ftpStream;
            if(!installing&&!exchange::StartPairedRemoval(relative))return false;
        }
        return installing?send("BUSY\n",5):send("ACCEPTED\n",9);
    }
    const bool save_get=op=="SAVEGET",save_list=op=="SAVEDIR",save_put=op=="SAVEPUT",save_mkdir=op=="SAVEMK";
    const bool save_io=save_get||save_list||save_put||save_mkdir;
    if(save_io){
        if(mode!=Mode::PairedWifi||!lifecycle::CanPoll()||relative.empty()||size>(1ULL<<40)||(size&&!save_put))return false;
        std::scoped_lock lock(queueMutex);if(installBusy||ftpStream||!jobs.empty())return send("BUSY\n",5);
    }
    const bool listing=op=="LIST"||save_list,library=op=="LIB",directory=op=="MKSD"||op=="MKUSB"||save_mkdir;
    Use use{};
    if(save_list||save_get)use=Use::SaveDownloads;else if(save_put||save_mkdir)use=Use::SaveUploads;else if(library)use=Use::Library;else if(listing)use=Use::BrowseUsb;
    else if(game)use=usb_game?Use::InstallUsb:Use::InstallSd;else if(op=="PORTSD"||op=="MKSD")use=Use::PortsSd;
    else if(op=="PORTUSB"||op=="MKUSB")use=Use::PortsUsb;else if(op=="REQUEST"||op=="REQUESTREVIEW")use=Use::Requests;else return false;
    if(relative.size()>740||relative.starts_with('/')||relative.find('\\')!=relative.npos)return false;
    if(library&&relative!="library.tsv"&&relative!="icons-index.tsv"){
        if(relative.size()!=14||!relative.starts_with("icons-")||!relative.ends_with(".tsv")||
           relative.substr(6,4).find_first_not_of("0123456789")!=relative.npos)return false;
    }
    const auto path=std::string(VolumeName(use))+":/"+std::string(relative);
    const auto reply=[&](const std::string& s){return send(s.data(),s.size());};
    if(listing){
        std::string resolved;auto* area=Route(path.c_str(),resolved,false,true);if(!area)return false;
        Dir* dir{};if(R_FAILED(area->OpenDir(resolved,&dir)))return false;ON_SCOPE_EXIT(area->CloseDir(dir));
        std::string body;
        for(;;){s64 count{};FsDirectoryEntry entry{};if(R_FAILED(area->ReadDir(dir,&count,&entry)))return false;if(!count)break;
            std::string name=entry.name;if(name.find_first_of("\r\n\t")!=name.npos)continue;
            body+=(entry.type==FsDirEntryType_Dir?"D\t":"F\t")+std::to_string(entry.file_size)+"\t"+name+"\n";
            if(body.size()>8*1024*1024)return false;
        }return reply("DATA "+std::to_string(body.size())+"\n")&&reply(body);
    }
    if(directory)return !bridge_mkdir(path.c_str())&&reply("OK\n");
    if(use==Use::Requests&&size>256)return false;
    File* file{};
    if(game){
        if(mode!=Mode::PairedWifi)return false;
        std::string dest,title;std::vector<u8> icon;
        auto* area=Route(path.c_str(),dest,true);
        if(!area)return reply("PACKAGE-PATH\n");
        if(!size || size>FtpStream::Limit)return reply("PACKAGE-SIZE\n");
        if(usb_game){
            if(!area->generation)return reply(pairedUsbProblem);
            nexus::Client usb;if(R_FAILED(usb.Check(area->generation)))return reply("USB-CHANGED\n");
        }
        s64 free{};const auto capacity=area->StreamFree(target,&free);
        if(R_FAILED(capacity))return reply(usb_game?"USB-CAPACITY\n":"STORAGE-CAPACITY\n");
        if(free<16*1024*1024)return reply("SPACE\n");
        {
            std::scoped_lock lock(queueMutex);
            if(installBusy||ftpStream||!jobs.empty())return reply("BUSY\n");
            // This explicit new paired upload starts a fresh stream after a completed failure.
            installFailed=false;
        }
        if(op!="GAME"){
            auto exact=[&](void* buf,size_t n){
                auto* dst=static_cast<u8*>(buf);
                while(n){int got=read(dst,n);if(got<=0||size_t(got)>n)return false;dst+=got;n-=got;}
                return true;
            };
            u8 header[6]{};
            if(!reply("CARD1\n")||!exact(header,sizeof(header)))return false;
            const size_t names=header[0]|(size_t(header[1])<<8);
            const u32 image=header[2]|(u32(header[3])<<8)|(u32(header[4])<<16)|(u32(header[5])<<24);
            if(names>240||image>nexus_badge::MaxJpeg)return false;
            title.resize(names);icon.resize(image);
            if(!exact(title.data(),names)||!exact(icon.data(),image))return false;
            if(title.find_first_of("/\\")!=title.npos)title.clear();
            title=activity::Clean(title,240);
            wifi::activity::Current().Title(title);
            if(!icon.empty()&&!nexus_badge::Jpeg(icon.data(),icon.size(),256))icon.clear();
        }
        const auto opened=area->ReceiveStream(dest,&file,target,s64(size),std::move(title),std::move(icon));
        if(R_FAILED(opened)){
            nexus::Log("pc-wifi-stream-start",opened,area->generation);
            char reason[32];std::snprintf(reason,sizeof(reason),"START %08X\n",unsigned(opened));return reply(reason);
        }
    }else if(bridge_open(&file,path.c_str(),(library||save_get)?FtpVfsOpenMode_READ:FtpVfsOpenMode_WRITE))return false;
    ON_SCOPE_EXIT(if(file)bridge_close(&file));
    constexpr size_t install_block=128*1024;
    auto buf=std::make_unique<unsigned char[]>(game?install_block:65536);
    if(library||save_get){
        s64 n{};if(R_FAILED(file->owner->Size(file,&n))||n<0||n>(save_get?(1LL<<40):8*1024*1024)||!reply("DATA "+std::to_string(n)+"\n"))return false;
        if(save_get)wifi::activity::Current().StartSending(n);
        while(n){
            int got=bridge_read(&file,buf.get(),std::min<s64>(n,65536));
            if(got<=0||!send(buf.get(),got))return false;
            if(save_get)wifi::activity::Current().Advance(got);
            n-=got;
        }
        return true;
    }
    if(!reply("READY\n"))return false;
    if(game){
        // Publish the first TLS record immediately so the installer can start.
        // Later records share one ring-buffer write and progress notification.
        bool first=true;
        while(size){
            const auto wanted=static_cast<size_t>(std::min<uint64_t>(size,install_block));
            size_t filled=0;
            do{
                int got=read(buf.get()+filled,wanted-filled);
                if(got<=0||size_t(got)>wanted-filled)return false;
                filled+=static_cast<size_t>(got);
            }while(!first&&filled<wanted);
            if(bridge_write(&file,buf.get(),filled)!=int(filled))return false;
            first=false;size-=filled;
        }
    }else while(size){
        const auto wanted=std::min<uint64_t>(size,65536);
        int got=read(buf.get(),wanted);
        if(got<=0||uint64_t(got)>wanted||bridge_write(&file,buf.get(),got)!=got)return false;
        size-=got;
    }
    if(bridge_finish(&file))return false;
    if(use!=Use::Requests)return reply("OK\n");
    // Finish the reply before the UI shuts down the transfer worker.
    // The request remains in the inbox for manual review if the link drops.
    auto request=sphaira::nexusapp::exchange::ValidateWifiRequest(relative);
    if(!request)return false;
    const auto acknowledged=reply(op=="REQUESTREVIEW"?"REVIEW\n":"OK\n");
    sphaira::nexusapp::exchange::QueueWifiReview(std::move(*request));
    return acknowledged;
}
FtpVfs bridge_vfs={
    .open=bridge_open,.read=bridge_read,.write=bridge_write,.seek=bridge_seek,.close=bridge_close,
    .isfile_open=bridge_isfile_open,.isfile_ready=bridge_isfile_open,
    .opendir=bridge_opendir,.readdir=bridge_readdir,.dirlstat=bridge_dirlstat,
    .closedir=bridge_closedir,.isdir_open=bridge_isdir_open,
    .stat=bridge_stat,.lstat=bridge_stat,.mkdir=bridge_mkdir,.unlink=bridge_denied,
    .rmdir=bridge_denied,.rename=bridge_rename,.finish=bridge_finish
};
std::vector<VfsNxCustomPath> FtpExtensions(){
    std::vector<VfsNxCustomPath> result;
    for(const auto& a:areas)result.push_back({.name=FtpName(a->use),.user=nullptr,.func=&bridge_vfs});
    return result;
}
}
}
namespace nexus::wifi {
bool Transfer(std::string_view op,std::string_view path,uint64_t size,const Read& read,const Send& send){return nexus::transfer::PairedTransfer(op,path,size,read,send);}
}
