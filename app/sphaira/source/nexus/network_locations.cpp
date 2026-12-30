#include "nexus/library_text.hpp"
#include "nexus/localize.hpp"
#include "nexus/usb_readiness.hpp"
// SPDX-License-Identifier: GPL-3.0-or-later
#include "utils/devoptab_common.hpp"
#include "utils/devoptab.hpp"
#include "nexus/network_location_core.hpp"
#include "nexus/network_session_passwords.hpp"
#include "nexus/network_socket_config.hpp"
#include "nexus/network_source.hpp"
#include "nexus/direct_play_inspect.hpp"
#include "nexus/direct_play_picker.hpp"
#include "nexus/title_catalogue.hpp"
#include "nexus/manager.hpp"
#include "nexus/linked_game_folder.hpp"
#ifdef NEXUS_NETWORK_DIRECT_PLAY
#include "nexus/network_play_route.hpp"
#include "nexus/network_sd_read.hpp"
#include "yati/yati.hpp"
#include <map>
#endif
#include "nexus/network_install.hpp"
#include "nexus/smb_discovery.hpp"
#include "nexus/network_shares.hpp"
#include "nexus/package.hpp"
#include "nexus/file_manager.hpp"
#include "nexus/lifecycle.hpp"
#include "nexus/update.hpp"
#include "nexus/transfer.hpp"
#include "nexus/nx_Client.hpp"
#include "ui/sidebar.hpp"
#include "ui/option_box.hpp"
#include "ui/progress_box.hpp"
#include "ui/menus/network_browser.hpp"
#include "utils/utils.hpp"
#include "app.hpp"
#include <minIni.h>
#include <sys/stat.h>
#include <dirent.h>
#include <cstdio>
#include <cstring>
#include <cerrno>
#include <set>
#include <mutex>
#include <charconv>
#include "nexus/paired_network_explorer.hpp"
#include "nexus/pc_scan.hpp"
#include "nexus/library_exchange.hpp"

namespace sphaira::devoptab {
namespace {
using namespace ui;
using namespace nexus::files;
using Connection=nexus::network::Connection;
using BrowserModel=nexus::network::browser::Model;
using BrowserState=std::shared_ptr<BrowserModel>;
using BrowserRow=nexus::network::browser::Row;
using BrowserKind=nexus::network::browser::Kind;
using SelectedNetworkFile=nexus::network::browser::SelectedFile;
constexpr Result IoError=MAKERESULT(Module_Libnx,LibnxError_IoError);
constexpr const char* ConfigPath="sdmc:/config/nexusmanager/network.ini";
nexus::network::SessionPasswords session_passwords;
enum class Purpose { Browse, Install, DirectPlay };
struct Session {
    Connection connection;
    fs::FsPath mount;std::string name,protocol;bool sockets{},network{};Purpose purpose{Purpose::Browse};
    u64 usb_generation{};
    bool paired_explorer{};
    Result Open(std::string* detail=nullptr){
        if(detail)detail->clear();
        const auto defaults=*socketGetDefaultInitConfig();
        const auto download=nexus::network::DownloadSocketConfig(defaults);
        auto socket_result=socketInitialize(&download);
        const bool fallback=socket_result==MAKERESULT(Module_Libnx,LibnxError_OutOfMemory)||
            socket_result==MAKERESULT(Module_Kernel,KernelError_OutOfMemory);
        if(fallback){
            // Failed libnx initialization cleans up its own allocation. Retry
            // only memory pressure, never an already-owned socket stack.
            nexus::Log("network-sockets-memory-fallback",socket_result);
            socket_result=socketInitialize(&defaults);
        }
        nexus::Log("network-sockets",socket_result);
        if(socket_result){
            if(detail)*detail=socket_result==MAKERESULT(Module_Libnx,LibnxError_AlreadyInitialized)
                ? "Another network connection is still open. Close the other network browser or transfer, then try again. If it remains open, close and reopen Nexus Manager."_nx
                : "The Switch network sockets could not be opened. Close and reopen Nexus Manager, check Wi-Fi, then try again."_nx;
            return socket_result;
        }
        sockets=true;
        nexus::Log("network-socket-pool",0,nexus::network::SocketTransferMemorySize(fallback?defaults:download));
        const auto network_result=nifmInitialize(NifmServiceType_User);
        nexus::Log("network-nifm",network_result);
        if(network_result){if(detail)*detail="The Switch network service could not be opened. Close and reopen Nexus Manager, check Wi-Fi, then try again."_nx;return network_result;}
        network=true;
        u32 address{};const auto address_result=nifmGetCurrentIpAddress(&address);
        const auto result=address_result?address_result:address?Result{}:nexus::Unavailable;
        // Record success/failure only; do not write the address or login data.
        nexus::Log("network-ip",result);
        if(result&&detail)*detail="The Switch does not have a usable network address. Connect it to the same local network as the NAS, then try again."_nx;
        return result;
    }
    ~Session(){if(network && !mount.empty())UmountNeworkDevice(mount);if(network)nifmExit();if(sockets)socketExit();}
};
using SessionPtr=std::shared_ptr<Session>;
void Message(const std::string& text){App::Push<OptionBox>(text,"OK",[](auto){});}
std::vector<Connection> Load(){
    std::vector<Connection> entries;
    ini_browse([](const char* section,const char* key,const char* value,void* arg)->int{
        auto& rows=*static_cast<std::vector<Connection>*>(arg);if(!section||!key||!value)return 1;
        if(rows.empty()||rows.back().name!=section){if(rows.size()>=64)return 0;rows.emplace_back();rows.back().name=section;}
        auto& c=rows.back();
        if(!strcmp(key,"protocol"))c.protocol=value;else if(!strcmp(key,"host"))c.host=value;
        else if(!strcmp(key,"share"))c.share=value;else if(!strcmp(key,"user"))c.user=value;else if(!strcmp(key,"domain"))c.domain=value;
        else if(!strcmp(key,"remember_password"))c.remember_password=strcmp(value,"0")!=0;
        return 1;
    },&entries,ConfigPath);
    return entries;
}
bool ReadSetting(const Connection& c,const char* key,std::string& value){
    value.clear();if(!ini_haskey(c.name.c_str(),key,ConfigPath))return false;
    std::array<char,600> text{};
    const auto size=ini_gets(c.name.c_str(),key,"",text.data(),static_cast<int>(text.size()),ConfigPath);
    if(size<0||size>=static_cast<int>(text.size())-1)return false;
    value.assign(text.data(),size);return true;
}
Result WriteSetting(const Connection& c,const char* key,const std::string& value){
    R_UNLESS(ini_puts(c.name.c_str(),key,value.c_str(),ConfigPath),IoError);
    std::string readback;R_UNLESS(ReadSetting(c,key,readback)&&readback==value,IoError);return 0;
}
constexpr std::array<const char*,10> PasswordFields{{"password_saved","password_hex_0","password_hex_1",
    "password_protocol","password_host","password_share","password_user","password_domain","pass","password"}};
Result ClearSavedPassword(const Connection& c){
    // Remove the commit marker first. A partial write/delete must never activate
    // old or incomplete credentials under an edited server/account.
    for(const auto* key:PasswordFields){
        R_UNLESS(ini_puts(c.name.c_str(),key,nullptr,ConfigPath),IoError);
        R_UNLESS(!ini_haskey(c.name.c_str(),key,ConfigPath),IoError);
    }
    return 0;
}
bool SavedEndpoint(const Connection& c){
    if(!nexus::network::Valid(c))return false;
    const auto rows=Load();return std::any_of(rows.begin(),rows.end(),[&](const auto& saved){
        return saved.name==c.name&&saved.remember_password==c.remember_password&&nexus::network::SameEndpoint(saved,c);
    });
}
bool ReadSavedPassword(const Connection& c,std::string& password){
    password.clear();if(c.protocol!="SMB"||!c.remember_password||!SavedEndpoint(c))return false;
    std::string text;if(!ReadSetting(c,"password_saved",text)||text!="1")return false;
    const std::array<std::pair<const char*,std::string>,5> binding{{{"password_protocol",c.protocol},{"password_host",c.host},{"password_share",c.share},{"password_user",c.user},{"password_domain",c.domain}}};
    for(const auto& [key,value]:binding)if(!ReadSetting(c,key,text)||text!=value)return false;
    std::string hex,tail;if(!ReadSetting(c,"password_hex_0",hex)||!ReadSetting(c,"password_hex_1",tail)||hex.size()>512||tail.size()>512)return false;
    hex+=tail;if(hex.size()%2)return false;
    auto digit=[](char c)->int{return c>='0'&&c<='9'?c-'0':c>='a'&&c<='f'?c-'a'+10:-1;};
    std::string decoded;decoded.reserve(hex.size()/2);
    for(size_t i=0;i<hex.size();i+=2){const auto hi=digit(hex[i]),lo=digit(hex[i+1]);if(hi<0||lo<0||!(hi||lo))return false;decoded+=static_cast<char>((hi<<4)|lo);}
    password=std::move(decoded);return true;
}
Result SavePassword(const Connection& c,const std::string& password){
    R_UNLESS(c.protocol=="SMB"&&c.remember_password&&SavedEndpoint(c)&&password.size()<=512&&password.find('\0')==password.npos,nexus::Invalid);
    std::string existing;if(ReadSavedPassword(c,existing)&&existing==password)return 0;
    R_TRY(ClearSavedPassword(c));
    // Hex preserves whitespace, quotes and INI comment characters exactly. It
    // is encoding, NOT encryption; the settings UI says this is stored on SD.
    std::string hex;hex.reserve(password.size()*2);constexpr char digits[]="0123456789abcdef";
    for(unsigned char byte:password){hex+=digits[byte>>4];hex+=digits[byte&15];}
    const std::array<std::pair<const char*,std::string>,7> fields{{{"password_protocol",c.protocol},{"password_host",c.host},{"password_share",c.share},{"password_user",c.user},{"password_domain",c.domain},{"password_hex_0",hex.substr(0,512)},{"password_hex_1",hex.size()>512?hex.substr(512):std::string{}}}};
    for(const auto& [key,value]:fields)R_TRY(WriteSetting(c,key,value));
    R_TRY(WriteSetting(c,"password_saved","1"));
    std::string readback;R_UNLESS(ReadSavedPassword(c,readback)&&readback==password,IoError);return 0;
}
bool KnownPassword(const Connection& c,std::string& password){
    if(c.protocol!="SMB"){password.clear();return false;}
    if(session_passwords.Find(c,password))return true;
    if(!ReadSavedPassword(c,password))return false;
    session_passwords.Remember(c,password);return true;
}
Result Save(const Connection& c,const std::string* password=nullptr){
    // minIni trims section names. Refuse a name that cannot reopen exactly;
    // the connection form removes accidental surrounding spaces first.
    R_UNLESS(nexus::network::Valid(c)&&c.name.front()!=' '&&c.name.back()!=' ',nexus::Invalid);
    R_UNLESS(!password||(password->size()<=512&&password->find('\0')==password->npos),nexus::Invalid);
    R_TRY(fs::FsNativeSd().CreateDirectoryRecursively("/config/nexusmanager"));
    std::string previous;if(!password&&ReadSavedPassword(c,previous))password=&previous;
    R_TRY(ClearSavedPassword(c));
    const std::array<std::pair<const char*,std::string>,6> values{{{"protocol",c.protocol},{"host",c.host},{"share",c.share},{"user",c.user},{"domain",c.domain},{"remember_password",c.remember_password?"1":"0"}}};
    // minIni misses some write/close/rename errors; verify every persisted value.
    for(const auto& [key,value]:values)R_TRY(WriteSetting(c,key,value));
    if(c.protocol=="SMB"&&c.remember_password&&password)R_TRY(SavePassword(c,*password));
    return 0;
}
Result SaveConnectedLocation(Connection c,const std::string& password){
    const auto rows=Load();
    // Reuse the saved endpoint's name; a new share on the same NAS gets its
    // own name instead of silently replacing another share or its login.
    const auto same=std::find_if(rows.begin(),rows.end(),[&](const auto& old){return nexus::network::SameEndpoint(old,c);});
    if(same!=rows.end())c.name=same->name;
    else {
        R_UNLESS(rows.size()<64,nexus::Invalid);
        const auto base=c.name;
        for(unsigned suffix=2;std::any_of(rows.begin(),rows.end(),[&](const auto& old){return old.name==c.name;});++suffix){
            R_UNLESS(suffix<=65,nexus::Invalid);const auto tail=" ("+std::to_string(suffix)+")";
            c.name=std::string(nexus::librarytext::Prefix(base,64-tail.size()))+tail;
        }
    }
    R_TRY(Save(c,&password));session_passwords.Remember(c,password);return 0;
}
void BrowseServerShares(Connection,const std::string&,Purpose);
Result Forget(const Connection& c){
    R_TRY(ClearSavedPassword(c));
    R_UNLESS(ini_puts(c.name.c_str(),nullptr,nullptr,ConfigPath),IoError);
    const auto rows=Load();R_UNLESS(std::none_of(rows.begin(),rows.end(),[&](const auto& row){return row.name==c.name;}),IoError);
    session_passwords.Forget(c);return 0;
}
struct Hash {Sha256Context ctx{};Hash(){sha256ContextCreate(&ctx);}void Update(const void* p,size_t n){sha256ContextUpdate(&ctx,p,n);}Digest Final(){Digest d{};sha256ContextGetHash(&ctx,d.data());return d;}};
// The transfer engine sees two fixed volumes: false=the pinned network mount,
// true=the pinned Nexus USB generation. It never opens or falls back to SD.
class CopyIO {
public:
    using Result=::Result;using Hash=::sphaira::devoptab::Hash;
    static constexpr Result Invalid=nexus::Invalid,Conflict=MAKERESULT(2,2);
private:
    SessionPtr session;ProgressBox* progress;u64 generation{};nexus::Client client;
    nexus::network::Source source;std::string stage,final,progress_path,progress_action;
    bool Owned(const std::string& path)const{return !stage.empty()&&Canonical(path)&&Within(path,stage);}
    Result Mutation(){R_TRY(Check());return nexus::CheckUsbMutationAllowed();}
public:
    CopyIO(SessionPtr s,ProgressBox* p,u64 g=0,std::string destination={}):session(std::move(s)),progress(p),generation(g),source(session->mount.toString(),[this]{return R_SUCCEEDED(Check());}),final(std::move(destination)){}
    ~CopyIO(){EndRead();}
    Result Check(){if(progress)R_TRY(progress->ShouldExitResult());R_UNLESS(nexus::lifecycle::CanPoll() && (session->paired_explorer ? nexus::transfer::LibraryStorageAvailable() && nexus::transfer::Active()==nexus::transfer::Mode::PairedWifi : nexus::transfer::Active()==nexus::transfer::Mode::Off),nexus::Unavailable);
        if(generation){R_TRY(client.Check(generation));NexusVsdStatus status{};R_TRY(client.VirtualSdStatus(status));R_UNLESS(!(status.flags&(NEXUS_VSD_ACTIVE|NEXUS_VSD_ARMED)),nexus::Unavailable);}return 0;}
    size_t BufferSize()const{return std::min<size_t>(256*1024,client.TransferLimit());}
    u64 work_total{},work_done{};
    void BeginWork(u64 total){work_total=std::max<u64>(total,1);work_done=0;if(progress)progress->SetDetailedProgress(0,"Preparing files"_nx,{},{});}
    void ReadProgress(u64 count){if(!progress)return;progress->AddTransferBytes(count);if(work_total){work_done=std::min(work_total,work_done+count);progress->SetDetailedProgress(nexus::WorkPart(work_done,work_total,98),progress_action,{},{});}}
    void Progress(const char* action,const std::string& path,u64 done,u64 total){if(!progress)return;if(progress_path!=path||progress_action!=action){progress->NewTransfer(path);progress_path=path;progress_action=action;}
        progress->SetTitle(path).SetActionName(action).UpdateTransfer(done,total).SetProgressNote("Keep the network and USB drive connected. The network source is kept."_nx);}
    void EndRead(){source.EndRead();}
    Result Stat(bool usb,const std::string& path,Entry& e,bool& exists){e={};exists=false;R_UNLESS(Canonical(path),Invalid);R_TRY(Check());
        if(usb){nexus::Info info{};auto rc=client.Stat(generation,path,info);if(rc==MAKERESULT(140,205))return 0;R_TRY(rc);R_UNLESS(info.directory<=1,Invalid);e.directory=info.directory;e.size=e.directory?0:info.size;}
        else {const auto error=source.Stat(path,e,exists);R_TRY(Check());if(error==ENOTSUP||error==EINVAL)return Invalid;R_UNLESS(!error,IoError);return 0;}
        e.path=path;exists=true;return 0;}
    Result List(bool usb,const std::string& path,std::vector<std::string>& names){names.clear();R_UNLESS(Canonical(path),Invalid);R_TRY(Check());
        if(usb){std::vector<nexus::Entry> entries;R_TRY(client.List(generation,path,entries));R_UNLESS(entries.size()<=MaxEntries,Invalid);for(const auto& e:entries){R_UNLESS(memchr(e.name,0,sizeof(e.name)),Invalid);names.emplace_back(e.name);}}
        else {const auto error=source.List(path,names);R_TRY(Check());R_UNLESS(!error,IoError);}
        return 0;}
    Result Read(bool usb,const std::string& path,u64 offset,void* data,size_t count,u64& actual){actual=0;R_UNLESS(Canonical(path)&&offset<=MaxBytes&&count<=MaxBytes-offset,Invalid);R_TRY(Check());
        if(usb){R_TRY(client.Read(generation,path,offset,data,count,actual));ReadProgress(actual);return 0;}
        const auto error=source.Read(path,offset,data,count,actual);R_TRY(Check());R_UNLESS(!error,IoError);ReadProgress(actual);return 0;}
    Result Preflight(u64 bytes){R_TRY(Check());nexus::Space space{};R_TRY(client.GetSpace(generation,space));R_UNLESS(bytes<=space.free&&space.free-bytes>=32*1024*1024,MAKERESULT(2,30));return 0;}
    Result NewStage(bool directory,u64 size,std::string& out){R_UNLESS(Safe(final),Invalid);std::array<u8,16> nonce{};randomGet(nonce.data(),nonce.size());stage=Child(Parent(final),std::string(StagePrefix)+nexusapp::HexId(nonce.data(),nonce.size()));
        Entry e;bool exists{};R_TRY(Stat(true,stage,e,exists));R_UNLESS(!exists,Conflict);out=stage;return directory?Directory(true,stage):Create(true,stage,size);}
    Result Directory(bool usb,const std::string& path){R_UNLESS(usb&&Owned(path),Invalid);R_TRY(Mutation());return client.CreateDirectory(generation,path);}
    Result Create(bool usb,const std::string& path,u64 size){R_UNLESS(usb&&Owned(path)&&size<=MaxBytes,Invalid);R_TRY(Mutation());return client.CreateFile(generation,path,size);}
    Result Write(bool usb,const std::string& path,u64 off,const void* data,size_t size){R_UNLESS(usb&&Owned(path),Invalid);R_TRY(Mutation());return client.Write(generation,path,off,data,size);}
    Result Flush(bool usb){R_UNLESS(usb,Invalid);R_TRY(Mutation());return client.Flush(generation);}
    Result Publish(const std::string& from,const std::string& to,bool){R_UNLESS(from==stage&&to==final&&Safe(to),Invalid);R_TRY(Mutation());return client.RenameNew(generation,from,to);}
    Result Remove(bool,const std::string&,u64,bool){return Invalid;} // copy-only
};
void Browse(SessionPtr,const std::string&,BrowserState state={});
void Destination(SessionPtr,const std::string&,const std::string&,BrowserState state={});
void Locations(const std::string&,Purpose);
void PrepareInstall(SessionPtr session,const Entry& item,nexus::Target target,bool reuse_existing_usb_only=false){
    auto generation=std::make_shared<u64>();
    const std::string destination=target==nexus::Target::Sd?"SD Card"_nx:"USB Drive"_nx;
    App::Push<ProgressBox>(0,"Check install destination"_nx,destination,[=](ProgressBox* p)->Result{
        R_TRY(p->ShouldExitResult());R_TRY(nexus::CheckUsbMutationAllowed());
        CopyIO io(session,p);Entry current;bool exists{};R_TRY(io.Stat(false,item.path,current,exists));
        R_UNLESS(exists&&!current.directory&&current.size==item.size&&nexus::package::Supported(item.path),nexus::Invalid);
        nexus::Space space{};R_TRY(nexus::QueryPhysicalSd(space));
        if(target==nexus::Target::Usb){nexus::Client usb;nexus::Status status{};R_TRY(nexus::AwaitUsbDestination(usb,0,status));*generation=status.generation;}
        R_TRY(nexus::QueryDestination(target,space));
        // NSP size is not installed size. Yati checks the real content sizes.
        if(!reuse_existing_usb_only)R_UNLESS(space.free>=32*1024*1024,MAKERESULT(2,30));return p->ShouldExitResult();
    },[=](Result rc){
        if(R_FAILED(rc)){App::PushErrorBox(rc,"Could not prepare this install. Check the NAS file and selected drive, finish other transfers and restore any pending USB library recovery before trying again. Nothing was installed."_nx);return;}
        App::Push<OptionBox>((reuse_existing_usb_only?"Tickets + link existing files\n\nRequired installed USB files must already exist. Missing or damaged files stop the operation; use a normal install after formatting a drive. No game files are copied or deleted.\n\n"_nx:std::string{})+"Install this file to "_nx+destination+"?\n\n"+Leaf(item.path)+"\nFrom: "_nx+session->protocol+" / "+session->name+"\n\nThe game file will be read directly from the NAS. No package copy is needed on SD or USB. The original file stays on the NAS.\n\nKeep the network and destination connected until finished."_nx,"Cancel"_nx,"Install"_nx,0,[=](auto choice){
            if(!choice||*choice!=1)return;
            auto diagnostic=std::make_shared<nexus::install::Diagnostic>();
            App::Push<ProgressBox>(0,"Install from "_nx+session->protocol,Leaf(item.path)+" > "+destination,[=](ProgressBox* p){
                return nexusapp::InstallNetworkPackage(p,session->mount.toString(),item.path,item.size,target,*generation,*diagnostic,nullptr,reuse_existing_usb_only);
            },[=](Result result){
                if(R_FAILED(result)){App::PushErrorBox(result,"Install from "_nx+session->protocol+" to "_nx+destination+" stopped.\n\n"+diagnostic->text);return;}
                Message("NAS install finished\n\nDestination: "_nx+destination+"\nFile: "_nx+Leaf(item.path)+"\n\n"+diagnostic->completion);
            },ProgressBoxOption::None,nexus::safety::Operation::MayWrite);
        });
    },ProgressBoxOption::None,nexus::safety::Operation::ReadOnly);
}
void ChooseInstallDestination(SessionPtr session,const Entry& item){
    auto menu=std::make_unique<Sidebar>("Choose install destination"_nx,Leaf(item.path),Sidebar::Side::RIGHT);
    menu->Add<SidebarEntryCallback>("SD Card"_nx,[=]{PrepareInstall(session,item,nexus::Target::Sd);},"Install the game directly from your NAS to the SD card."_nx);
    menu->Add<SidebarEntryCallback>("USB Drive"_nx,[=]{PrepareInstall(session,item,nexus::Target::Usb);},"Install the game directly from your NAS to the connected USB drive."_nx);
    menu->Add<SidebarEntryCallback>("Tickets + link existing files"_nx,[=]{PrepareInstall(session,item,nexus::Target::Usb,true);},true,"Use files already installed on USB. Check them, restore permissions and add the game to HOME."_nx);
    App::Push(std::move(menu));
}
class DirectScanSource final:public yati::source::Base {
    CopyIO& io;
    const Entry& file;
    bool usb;
public:
    DirectScanSource(CopyIO& input,const Entry& entry,bool on_usb):io(input),file(entry),usb(on_usb){}
    Result Read(void* data,s64 at,s64 length,u64* actual) override {
        R_UNLESS(actual && at>=0 && length>=0 && u64(at)<=file.size,nexus::Invalid);
        return io.Read(usb,file.path,at,data,std::min<u64>(length,file.size-at),*actual);
    }
};

void ScanDirectFolder(SessionPtr,const std::string&);
Result MountLocation(SessionPtr,const Connection&,const std::string&,std::string&,bool writable=false);
std::string PackageSize(const Entry& file){
    const std::string label=nexus::package::Label(file.path);
    return (label.empty()?std::string{}:label+"  ")+utils::formatSizeStorage(file.size);
}

Result ConvertOnNas(SessionPtr session,ProgressBox* p,const Entry& file,std::string& detail){
    const auto& c=session->connection;
    const auto output=nexus::linked_folder::LinkPath(file.path);
    R_UNLESS((c.protocol=="SMB" || c.protocol=="NFS") && !file.directory && Canonical(file.path) && output!=file.path,nexus::Invalid);
    std::string password;
    const bool known=KnownPassword(c,password);
    R_UNLESS(c.protocol!="SMB" || c.user.empty() || known,nexus::Unavailable);
    // The browser remains read-only. This second mount exists only for the confirmed conversion.
    auto writer=std::make_shared<Session>();
    R_TRY(MountLocation(writer,c,password,detail,true));
    ON_SCOPE_EXIT(UmountNeworkDevice(writer->mount));
    CopyIO io(session,p);
    DirectScanSource source(io,file,false);
    detail="Could not convert the package. Check the source file and available space on the NAS."_nx;
    return yati::ConvertNasPackage(p,{&source,file.path,file.size},output,writer->mount.toString(),c.protocol=="NFS",detail);
}
void OfferNasConversion(SessionPtr session,const Entry& file){
    const auto out=nexus::linked_folder::LinkPath(file.path);
    auto prompt=std::string(nexus::package::Label(file.path))+" "+std::string("needs conversion for Direct Play. Save a playable copy beside the original on your NAS? The share needs write access and space for the expanded file."_nx)+"\n\n"+Leaf(out);
    App::Push<OptionBox>(prompt,"Cancel"_nx,"Convert on NAS"_nx,0,[=](auto choice){
        if(!choice || *choice!=1)return;
        auto detail=std::make_shared<std::string>();
        App::Push<ProgressBox>(0,"Converting on NAS"_nx,Leaf(file.path),[=](ProgressBox* p){return ConvertOnNas(session,p,file,*detail);},
            [=](Result rc){
                if(R_FAILED(rc)){App::PushErrorBox(rc,*detail);return;}
                App::Push<OptionBox>(Leaf(out)+"\n"+std::string("Saved on the NAS. Scan this folder to link the game and its updates to HOME?"_nx),
                    "Done"_nx,"Scan folder"_nx,0,[=](auto scan){if(scan && *scan==1)ScanDirectFolder(session,Parent(out));});
            },ProgressBoxOption::None,nexus::safety::Operation::MayWrite);
    });
}

#ifdef NEXUS_NETWORK_DIRECT_PLAY
#include "network_play_action.inc"
#endif
void PickPackage(SessionPtr session,const Entry& item){
    auto menu=std::make_unique<Sidebar>("Picked file"_nx,Leaf(item.path),Sidebar::Side::RIGHT);
#ifdef NEXUS_NETWORK_DIRECT_PLAY
    const auto kind=nexus::package::Classify(item.path);
    if(kind==nexus::package::Kind::Nsp || kind==nexus::package::Kind::Xci)
        menu->Add<SidebarEntryCallback>("Direct Play from server"_nx,[=]{LinkNetworkGame(session,item);},"Link this file to HOME and read it from your server as you play."_nx);
#endif
    if(nexus::linked_folder::LinkPath(item.path)!=item.path && (session->protocol=="SMB" || session->protocol=="NFS"))
        menu->Add<SidebarEntryCallback>("Convert on NAS"_nx,[=]{OfferNasConversion(session,item);},"Keep the original and create a playable file in the same folder."_nx);
    menu->Add<SidebarEntryCallback>("Install picked file"_nx,[=]{ChooseInstallDestination(session,item);},"Next choose SD Card or USB Drive. The original file stays on the NAS."_nx);
    App::Push(std::move(menu));
}
struct NetworkQueueRecord {
    enum class State {Waiting,Finished,Skipped,Failed,Cancelled};
    SelectedNetworkFile file;
    State state{State::Waiting};Result result{};
    size_t installed_records{},skipped_records{};bool attempted{};
    std::string detail{};
};
using NetworkQueueReport=std::vector<NetworkQueueRecord>;
Result CheckInstallQueue(SessionPtr session,ProgressBox* progress,nexus::Target target,u64 generation){
    R_UNLESS(progress&&session&&!session->mount.empty()&&(target==nexus::Target::Sd||target==nexus::Target::Usb),nexus::Invalid);
    R_TRY(progress->ShouldExitResult());
    R_UNLESS(nexus::lifecycle::CanPoll()&&nexus::transfer::Active()==nexus::transfer::Mode::Off,nexus::Unavailable);
    // A queue is bound to this one mounted session. Do not reconnect, fall
    // back to another share, or pick up a replacement destination drive.
    location::StdioEntries devices;R_TRY(GetNetworkDevices(devices));
    const auto device=std::find_if(devices.begin(),devices.end(),[&](const auto& entry){return entry.mount==session->mount.toString();});
    R_UNLESS(device!=devices.end()&&(device->flags&location::FsEntryFlag::FsEntryFlag_ReadOnly)&&
        !(device->flags&location::FsEntryFlag::FsEntryFlag_NoStatFile),nexus::Unavailable);
    R_TRY(nexus::CheckUsbMutationAllowed());nexus::Space space{};R_TRY(nexus::QueryPhysicalSd(space));
    if(target==nexus::Target::Usb){R_UNLESS(generation,nexus::Invalid);nexus::Client usb;R_TRY(usb.Check(generation));}
    else R_UNLESS(!generation,nexus::Invalid);
    return 0;
}
Result RunInstallQueue(SessionPtr session,const std::vector<SelectedNetworkFile>& files,nexus::Target target,u64 generation,ProgressBox* progress,NetworkQueueReport& report,bool reuse_existing_usb_only=false){
    report.clear();for(const auto& file:files)report.push_back({file});
    R_UNLESS(session&&progress&&!files.empty(),nexus::Invalid);
    if(files.size()>nexus::network::browser::MaxSelection){report.front().state=NetworkQueueRecord::State::Failed;report.front().result=nexus::Invalid;report.front().detail="Select up to 64 files for one queue."_nx;return nexus::Invalid;}
    std::set<std::string> paths;
    for(auto& row:report)if(!Canonical(row.file.path)||!nexus::package::Supported(row.file.path)||row.file.size<16||row.file.size>MaxBytes||!paths.insert(row.file.path).second){
        row.state=NetworkQueueRecord::State::Failed;row.result=nexus::Invalid;row.detail="This selection is no longer valid. Browse the NAS and select the file again."_nx;return row.result;
    }
    u64 all_bytes{},finished_bytes{};for(const auto& row:report)all_bytes+=row.file.size;
    for(size_t i=0;i<report.size();++i){
        progress->SetItem(report[i].file.path);
        ui::ProgressScope package_scope(progress,nexus::WorkPart(finished_bytes,all_bytes),nexus::WorkPart(finished_bytes+report[i].file.size,all_bytes));finished_bytes+=report[i].file.size;
        auto& row=report[i];
        nexus::Log("install-network-source",0,session->protocol=="SMB"?1:2);
        progress->SetImage(0).SetTitle(Leaf(row.file.path)).SetProgressNote({});
        progress->SetActionName("Install "_nx+std::to_string(i+1)+" / "+std::to_string(report.size())+" from "_nx+session->protocol);
        auto result=CheckInstallQueue(session,progress,target,generation);
        if(R_SUCCEEDED(result)){
            nexus::install::Diagnostic diagnostic;nexusapp::NetworkInstallOutcome outcome;
            result=nexusapp::InstallNetworkPackage(progress,session->mount.toString(),row.file.path,row.file.size,target,generation,diagnostic,&outcome,reuse_existing_usb_only);
            row.attempted=outcome.attempted;row.installed_records=outcome.installed_records;row.skipped_records=outcome.skipped_records;
            row.detail=R_SUCCEEDED(result)?diagnostic.completion:diagnostic.text;
        }else row.detail="The queue stopped before this file started. Check the network connection and the selected destination before retrying."_nx;
        row.result=result;
        if(R_FAILED(result)){
            row.state=progress->ShouldExit()?NetworkQueueRecord::State::Cancelled:NetworkQueueRecord::State::Failed;
            if(row.state==NetworkQueueRecord::State::Cancelled&&!row.attempted)row.detail="Cancelled before this file started."_nx;
            return result;
        }
        row.state=row.installed_records?NetworkQueueRecord::State::Finished:NetworkQueueRecord::State::Skipped;
        // Recheck the same mount and generation before the next file. A user
        // cancellation arriving at this boundary must stop the queue too.
    }
    return 0;
}
std::string InstallQueueSummary(const NetworkQueueReport& report,const std::string& destination){
    size_t installed{},skipped{},failed{},cancelled{},waiting{};
    for(const auto& row:report)switch(row.state){
        case NetworkQueueRecord::State::Finished:++installed;break;
        case NetworkQueueRecord::State::Skipped:++skipped;break;
        case NetworkQueueRecord::State::Failed:++failed;break;
        case NetworkQueueRecord::State::Cancelled:++cancelled;break;
        case NetworkQueueRecord::State::Waiting:++waiting;break;
    }
    std::string text="NAS install queue "_nx+std::string(failed||cancelled||waiting?"stopped":"finished")+"\n\nDestination: "_nx+destination+
        "\nInstalled: "+std::to_string(installed)+" files\nSkipped: "+std::to_string(skipped)+" files\nFailed: "+std::to_string(failed)+
        " files\nCancelled: "+std::to_string(cancelled)+" files\nNot started: "_nx+std::to_string(waiting)+" files\n\n";
    for(const auto& row:report){
        const char* status="Not started"_nx;
        switch(row.state){case NetworkQueueRecord::State::Finished:status="Installed"_nx;break;case NetworkQueueRecord::State::Skipped:status="Skipped"_nx;break;
            case NetworkQueueRecord::State::Failed:status="Failed"_nx;break;case NetworkQueueRecord::State::Cancelled:status="Cancelled"_nx;break;case NetworkQueueRecord::State::Waiting:break;}
        text+=std::string(status)+": "+row.file.path+"\n";
        if(!row.detail.empty())text+=row.detail+"\n";
        if((row.state==NetworkQueueRecord::State::Failed||row.state==NetworkQueueRecord::State::Cancelled)&&(row.installed_records||row.skipped_records))
            text+="Completed entries before stopping: "_nx+std::to_string(row.installed_records)+" installed, "+std::to_string(row.skipped_records)+" skipped.\n";
        if(row.result){char code[32]{};std::snprintf(code,sizeof(code),"Error: 0x%08X\n",unsigned(row.result));text+=code;}
        text+='\n';
    }
    text+="The original files stay on the NAS. Files that failed, were cancelled or were not started remain selected for review and retry."_nx;
    return text;
}
void PrepareInstallQueue(SessionPtr session,std::vector<SelectedNetworkFile> files,nexus::Target target,std::weak_ptr<BrowserModel> browser,bool reuse_existing_usb_only=false){
    if(files.empty())return;
    auto generation=std::make_shared<u64>();const std::string destination=target==nexus::Target::Sd?"SD Card"_nx:"USB Drive"_nx;
    App::Push<ProgressBox>(0,"Check selected files"_nx,std::to_string(files.size())+" files > "_nx+destination,[=](ProgressBox* progress)->Result{
        R_UNLESS(files.size()<=nexus::network::browser::MaxSelection,nexus::Invalid);
        if(target==nexus::Target::Usb){nexus::Client usb;nexus::Status status{};R_TRY(nexus::AwaitUsbDestination(usb,0,status));*generation=status.generation;}
        R_TRY(CheckInstallQueue(session,progress,target,*generation));
        CopyIO io(session,progress);std::set<std::string> paths;
        for(const auto& file:files){
            R_TRY(progress->ShouldExitResult());R_UNLESS(Canonical(file.path)&&nexus::package::Supported(file.path)&&file.size>=16&&file.size<=MaxBytes&&paths.insert(file.path).second,nexus::Invalid);
            Entry current;bool exists{};R_TRY(io.Stat(false,file.path,current,exists));
            // Refresh never silently accepts changed files into an old
            // selection: unmark/reselect them to review their new size.
            R_UNLESS(exists&&!current.directory&&current.size==file.size,nexus::Invalid);
        }
        nexus::Space space{};R_TRY(nexus::QueryDestination(target,space));if(!reuse_existing_usb_only)R_UNLESS(space.free>=32*1024*1024,MAKERESULT(2,30));return progress->ShouldExitResult();
    },[=](Result result){
        if(R_FAILED(result)){App::PushErrorBox(result,"Could not prepare the selected files. Check the NAS and destination. If a selected file was replaced, refresh the folder, unmark it and select it again. Nothing was installed; your selection was kept."_nx);return;}
        std::string message=(reuse_existing_usb_only?"Tickets + link existing files\n\nRequired installed USB files must already exist. Missing or damaged files stop the queue; use a normal install after formatting a drive. No game files are copied or deleted.\n\n"_nx:std::string{})+"Install "_nx+std::to_string(files.size())+" files to "_nx+destination+"?\n\n";
        for(const auto& file:files)message+=file.path+"\n";
        message+="\nFiles install one after another directly from the NAS. Original files are kept. The queue stops if an install fails or you cancel. Keep the network and destination connected."_nx;
        App::Push<OptionBox>(message,"Cancel"_nx,"Install all"_nx,0,[=](auto choice){
            if(!choice||*choice!=1)return;
            auto report=std::make_shared<NetworkQueueReport>();
            for(const auto& file:files)report->push_back({file});
            App::Push<ProgressBox>(0,"Install selected files"_nx,destination,[=](ProgressBox* progress){return RunInstallQueue(session,files,target,*generation,progress,*report,reuse_existing_usb_only);},[=](Result result){
                if(R_FAILED(result)&&std::none_of(report->begin(),report->end(),[](const auto& row){return row.state==NetworkQueueRecord::State::Failed||row.state==NetworkQueueRecord::State::Cancelled;})){
                    auto failed=std::find_if(report->begin(),report->end(),[](const auto& row){return row.state==NetworkQueueRecord::State::Waiting;});
                    if(failed==report->end())failed=std::prev(report->end());
                    failed->state=result==Result_TransferCancelled?NetworkQueueRecord::State::Cancelled:NetworkQueueRecord::State::Failed;
                    failed->result=result;failed->detail="The queue could not start or finish safely. Check the connection and review this selection before retrying."_nx;
                }
                std::vector<std::string> completed;
                for(const auto& row:*report)if(row.state==NetworkQueueRecord::State::Finished||row.state==NetworkQueueRecord::State::Skipped)completed.push_back(row.file.path);
                if(auto state=browser.lock())state->RemoveSelected(completed);
                Message(InstallQueueSummary(*report,destination));
            },ProgressBoxOption::None,nexus::safety::Operation::MayWrite);
        });
    },ProgressBoxOption::None,nexus::safety::Operation::ReadOnly);
}
void ChooseQueueDestination(SessionPtr session,std::vector<SelectedNetworkFile> files,std::weak_ptr<BrowserModel> browser){
    if(files.empty())return;
    auto menu=std::make_unique<Sidebar>("Install selected files"_nx,std::to_string(files.size())+" files selected"_nx,Sidebar::Side::RIGHT);
    // The picker captures this reviewed queue. Close it when a destination is
    // chosen so returning from the report cannot replay a stale selection.
    menu->Add<SidebarEntryCallback>("SD Card"_nx,[=]{PrepareInstallQueue(session,files,nexus::Target::Sd,browser);},true,"Install every selected file directly from the NAS to the SD card."_nx);
    menu->Add<SidebarEntryCallback>("USB Drive"_nx,[=]{PrepareInstallQueue(session,files,nexus::Target::Usb,browser);},true,"Install every selected file directly from the NAS to the connected USB drive."_nx);
    menu->Add<SidebarEntryCallback>("Tickets + link existing files"_nx,[=]{PrepareInstallQueue(session,files,nexus::Target::Usb,browser,true);},true,"Use files already installed on USB. Check them, restore permissions and add the game to HOME."_nx);
    App::Push(std::move(menu));
}
void ReviewCopy(SessionPtr session,const std::string& source,const std::string& directory,u64 generation){
    auto snapshot=std::make_shared<Snapshot>();const auto final=Child(directory,Leaf(source));
    App::Push<ProgressBox>(0,"Checking network files"_nx,Leaf(source),[=](ProgressBox* p)->Result{
        R_UNLESS(Safe(source)&&SafeDirectory(directory)&&Safe(final),nexus::Invalid);CopyIO io(session,p,generation,final);R_TRY(io.Check());
        R_TRY(CheckSpelling(io,true,directory));Entry existing;bool exists{};R_TRY(io.Stat(true,final,existing,exists));R_UNLESS(!exists,CopyIO::Conflict);
        R_TRY(Prepare(io,false,source,*snapshot));R_UNLESS(ValidDestination(false,true,*snapshot,final),nexus::Invalid);return io.Preflight(snapshot->bytes);
    },[=](Result rc){if(R_FAILED(rc)){App::PushErrorBox(rc,"Could not prepare this copy. Check the network and USB drive. The destination must have free space and must not already contain this name. Protected folders, links and unsupported names cannot be copied."_nx);return;}
        App::Push<OptionBox>("Copy to USB?\n\nFrom: "_nx+session->name+":"+source+"\nTo: USB:"_nx+final+"\n\n"+std::to_string(snapshot->entries.size())+" items, "_nx+std::to_string(snapshot->bytes)+" bytes.\n\nThe copy is verified before it is published. Existing files are never replaced. The network source is kept."_nx,"Cancel"_nx,"Copy"_nx,0,[=](auto choice){
            if(!choice||*choice!=1)return;auto report=std::make_shared<Report>();
            App::Push<ProgressBox>(0,"Copying to USB"_nx,Leaf(source),[=](ProgressBox* p){CopyIO io(session,p,generation,final);return nexus::files::Transfer(io,false,true,*snapshot,final,false,*report);},[=](Result result){
                if(R_SUCCEEDED(result)){Message("Copy complete\n\nUSB:"_nx+final+"\n\nThe copy was verified. The network source was kept."_nx);return;}
                auto detail="Copy stopped. The network source was kept.\n\n"_nx+report->detail;
                if(report->published)detail+="\nThe verified copy reached USB:"_nx+final+". The final flush was not confirmed; reconnect and check it before use."_nx;
                if(!report->staged_path.empty())detail+="\nA temporary item may remain at USB:"_nx+report->staged_path+". File manager can review and delete it."_nx;
                detail+="\nCheck the network connection, share permissions, USB drive and available space, then retry."_nx;App::PushErrorBox(result,detail);
            });
        });
    },ProgressBoxOption::None,nexus::safety::Operation::ReadOnly);
}
void Destination(SessionPtr session,const std::string& source,const std::string& directory,BrowserState browser){
    const bool initial=!browser;if(!browser)browser=std::make_shared<BrowserModel>();
    auto entries=std::make_shared<std::vector<nexusapp::Item>>();auto generation=std::make_shared<u64>();
    App::Push<ProgressBox>(0,"Choose a USB folder"_nx,directory,[=](ProgressBox* p){return nexusfiles::ListFiles(p,true,directory,*entries,*generation);},[=](Result rc){
        if(R_FAILED(rc)){App::PushErrorBox(rc,"Could not read the USB drive. Your current folder is still open. Reconnect it and try again."_nx);return;}
        std::erase_if(*entries,[](const auto& e){return !e.directory||!SafeDirectory(e.path);});
        std::vector<BrowserRow> rows;std::weak_ptr<BrowserModel> weak=browser;
        rows.push_back({"Copy into this folder","Review copy",BrowserKind::Action,[=]{ReviewCopy(session,source,directory,*generation);}});
        for(const auto& item:*entries)rows.push_back({item.name,"Folder"_nx,BrowserKind::Folder,[=]{if(auto state=weak.lock())Destination(session,source,item.path,state);}});
        std::function<void()> back;if(directory!="/")back=[=]{if(auto state=weak.lock())Destination(session,source,Parent(directory),state);};
        browser->Replace("Choose USB destination"_nx,"USB:"+directory,std::move(rows),"Open a folder, then choose Copy into this folder to review and confirm."_nx,"No subfolders"_nx,std::move(back),[=]{if(auto state=weak.lock())Destination(session,source,directory,state);});
        if(initial)App::Push<ui::menu::network::Browser>(browser);
    },ProgressBoxOption::None,nexus::safety::Operation::ReadOnly);
}
#include "direct_play_scan.inc"
void BrowseGameFolders(SessionPtr session,const std::string& path,BrowserState browser){
    const bool initial=!browser;
    if(initial)browser=std::make_shared<BrowserModel>();
    const bool usb=session->protocol=="USB";
    const bool local=usb || session->protocol=="SD";
    auto folders=std::make_shared<std::vector<Entry>>();
    App::Push<ProgressBox>(0,"Opening folder"_nx,path,[=](ProgressBox* p)->Result{
        CopyIO io(session,p,session->usb_generation);
        std::vector<std::string> names;
        R_TRY(io.List(usb,path,names));
        for(const auto& name:names){
            if(nexus::direct_play::SkipDirectory(name,local,session->protocol=="SD"))continue;
            const auto child=Child(path,name);
            if(!Canonical(child))continue;
            Entry item;bool exists{};
            const auto rc=io.Stat(usb,child,item,exists);
            if(rc==nexus::Invalid)continue;
            R_TRY(rc);
            if(!exists)continue;
            if(item.directory || nexus::package::Supported(item.path))folders->push_back(item);
        }
        std::sort(folders->begin(),folders->end(),[](const Entry& a,const Entry& b){return Fold(a.path)<Fold(b.path);});
        return 0;
    },[=](Result rc){
        if(R_FAILED(rc)){App::PushErrorBox(rc,"Could not open this folder. Check that the source is connected and try again."_nx);return;}
        std::weak_ptr<BrowserModel> weak=browser;
        auto rows=nexus::direct_play::FolderRows(path,*folders,
            [session,weak](const auto& child){if(auto state=weak.lock())BrowseGameFolders(session,child,state);},
            [session](const auto& child){ScanDirectFolder(session,child);});
        for(const auto& file:*folders)if(!file.directory){
            rows.push_back({Leaf(file.path),PackageSize(file),BrowserKind::File,[=]{
                if(!local && nexus::linked_folder::LinkPath(file.path)!=file.path){OfferNasConversion(session,file);return;}
                ScanDirectFolder(session,Parent(file.path));
            }});
        }
        std::function<void()> back;
        if(path!=nexus::network::StartFolder(session->connection))back=[session,weak,path]{if(auto state=weak.lock())BrowseGameFolders(session,Parent(path),state);};
        browser->Replace(std::string("Direct Play"_nx)+" / "+session->name,path,std::move(rows),
            "Highlight a folder and press Y to scan it, or open it and choose Scan this folder."_nx,
            "Choose Scan this folder to look for games."_nx,
            std::move(back),[session,weak,path]{if(auto state=weak.lock())BrowseGameFolders(session,path,state);},path=="/" ? std::string{} : Parent(path));
        if(initial)App::Push<ui::menu::network::Browser>(browser);
    },ProgressBoxOption::None,nexus::safety::Operation::ReadOnly);
}
void Browse(SessionPtr session,const std::string& path,BrowserState browser){
    const bool initial=!browser;if(!browser)browser=std::make_shared<BrowserModel>();
    auto entries=std::make_shared<std::vector<Entry>>();auto skipped=std::make_shared<size_t>();
    App::Push<ProgressBox>(0,"Reading network folder"_nx,session->name+":"+path,[=](ProgressBox* p)->Result{
        CopyIO io(session,p);std::vector<std::string> names;R_TRY(io.List(false,path,names));
        for(const auto& name:names){const auto child=Child(path,name);if(!Canonical(child)){++*skipped;continue;}Entry e;bool exists{};const auto rc=io.Stat(false,child,e,exists);if(rc==nexus::Invalid){++*skipped;continue;}R_TRY(rc);R_UNLESS(exists,nexus::Invalid);
            if((session->purpose==Purpose::Install)&&!e.directory&&!nexus::package::Supported(e.path))continue;
            entries->push_back(e);}
        std::sort(entries->begin(),entries->end(),[](const auto& a,const auto& b){return a.directory!=b.directory?a.directory>b.directory:Fold(a.path)<Fold(b.path);});return 0;
    },[=](Result rc){if(R_FAILED(rc)){App::PushErrorBox(rc,std::string("Could not read this network folder."_nx)+(initial?"":" Your current folder is still open."_nx)+" Check the connection and share permissions; reconnect if the server disconnected."_nx);return;}
        std::vector<BrowserRow> rows;std::weak_ptr<BrowserModel> weak=browser;
#ifdef NEXUS_NETWORK_DIRECT_PLAY
        rows.push_back({"Scan this folder for Direct Play"_nx,"Include subfolders"_nx,BrowserKind::Action,
            [session,path]{ScanDirectFolder(session,path);}});
#endif
        if(path!="/"&&!(session->purpose==Purpose::Install))rows.push_back({"Copy this folder to USB","Choose destination",BrowserKind::Action,[=]{Destination(session,path,"/");}});
        for(const auto& item:*entries)rows.push_back({Leaf(item.path),item.directory?"Folder"_nx:PackageSize(item),item.directory?BrowserKind::Folder:BrowserKind::File,[=]{
            if(item.directory){if(auto state=weak.lock())Browse(session,item.path,state);}
            else if(nexus::package::Supported(item.path))PickPackage(session,item);else Destination(session,item.path,"/");
        },!item.directory&&nexus::package::Supported(item.path)?item.path:std::string{},item.size});
        std::function<void()> back;if(path!=nexus::network::StartFolder(session->connection))back=[=]{if(auto state=weak.lock())Browse(session,Parent(path),state);};
        std::string help=(session->purpose==Purpose::Install)?"A opens options. X installs the highlighted file. Mark up to 64 files with Y to install them together."_nx:"Select a game package to install, or another file to copy to USB. Mark packages to install together."_nx;
        if(*skipped)help+=" "+std::to_string(*skipped)+" unsupported items hidden."_nx;
        browser->Replace((session->purpose==Purpose::Install)?"Install Games / Browse "_nx+session->protocol:"File manager / "_nx+session->protocol,session->name+":"+path,std::move(rows),help,
            (session->purpose==Purpose::Install)?"No supported game files in this folder"_nx:"This folder is empty"_nx,std::move(back),[=]{if(auto state=weak.lock())Browse(session,path,state);},
            path=="/" ? std::string{} : session->name+":"+Parent(path));
        browser->SetSelectionAction([session,weak](std::vector<SelectedNetworkFile> files){ChooseQueueDestination(session,std::move(files),weak);});
        if(initial)App::Push<ui::menu::network::Browser>(browser);
    },ProgressBoxOption::None,nexus::safety::Operation::ReadOnly);
}
void EditConnectionAfterFailure(const Connection&,Purpose);
Result MountLocation(SessionPtr session,const Connection& c,const std::string& password,std::string& detail,bool writable){
    common::MountConfig config;config.name=c.name;config.url=nexus::network::Url(c);config.user=c.user;config.pass=password;config.read_only=!writable;config.no_stat_file=false;config.no_stat_dir=false;
    if(writable)config.extra["nexus_conversion"]="1";
    config.timeout=c.protocol=="SMB"?10:10000;config.extra["domain"]=c.domain;config.extra["host"]=c.host;config.extra["share"]=nexus::network::ShareRoot(c);
    Result connected=nexus::Unavailable;
    if(c.protocol=="SMB"){
#ifdef ENABLE_DEVOPTAB_SMB2
        connected=common::ConnectSmbShare(config,session->mount,detail);
#else
        detail="This build does not include SMB network locations."_nx;
#endif
    }else{
#ifdef ENABLE_DEVOPTAB_NFS
        connected=common::ConnectNfsShare(config,session->mount,detail);
#else
        detail="This build does not include NFS network locations."_nx;
#endif
    }
    return connected;
}
void Connect(const Connection& c,const std::string& password,Purpose purpose=Purpose::Browse,bool form_open=false){
    // libnx sockets are process-wide: finish the read-only startup check
    // before a NAS session takes ownership of the network services.
    nexus::updates::StopStartupCheck();
    if(App::IsApplet()){Message("Open Nexus Manager in full-memory mode, or use its HOME app, to connect to a network location."_nx);return;}
    if(!nexus::network::Valid(c)){Message("Enter a location name, server hostname or IPv4 address, and share. SMB needs a share name such as Games. NFS needs the full export path such as /srv/games. Do not put a URL or login details in the server field."_nx);return;}
    session_passwords.Remember(c,password);
    auto session=std::make_shared<Session>();session->connection=c;session->name=c.name;session->protocol=c.protocol;session->purpose=purpose;auto detail=std::make_shared<std::string>();
    App::Push<ProgressBox>(0,"Connecting"_nx,c.name,[=](ProgressBox* p)->Result{
        R_TRY(p->ShouldExitResult());
        *detail="Finish PC transfer and connect the Switch to the same network as the server, then try again."_nx;
        R_UNLESS(nexus::transfer::Active()==nexus::transfer::Mode::Off,nexus::Unavailable);
        R_TRY(session->Open(detail.get()));
        R_TRY(MountLocation(session,c,password,*detail));
        if(p->ShouldExit())*detail="Connection cancelled. No files were changed."_nx;
        return p->ShouldExitResult();
    },[=](Result rc){if(R_FAILED(rc)){
        // Mount failures also include transient network/server errors. Keep the
        // login and expose the existing form for either retry or explicit edit.
        if(!form_open)EditConnectionAfterFailure(c,purpose);
        App::PushErrorBox(rc,*detail+"\n\nYour settings and login were kept. Retry Browse or edit the connection."_nx);return;
    }
        const auto saved=SaveConnectedLocation(c,password);
        if(R_SUCCEEDED(saved)){
            for(const auto& row:Load())if(nexus::network::SameEndpoint(row,c)){session->connection=row;break;}
        }
        const auto start=nexus::network::StartFolder(c);
        if(purpose==Purpose::DirectPlay)BrowseGameFolders(session,start,{});
        else Browse(session,start);
        if(R_FAILED(saved))App::PushErrorBox(saved,"Connected, but this location could not be saved on the SD card. You can browse now; check SD write access or remove an unused saved location before the next boot."_nx);
    },ProgressBoxOption::None,nexus::safety::Operation::ReadOnly);
}
bool PromptNetworkPassword(const Connection& c,std::string& password){
    if(App::IsApplet()){Message("Open Nexus Manager in full-memory mode, or use its HOME app, to connect to a network location."_nx);return false;}
    SwkbdConfig keyboard{};const auto created=swkbdCreate(&keyboard,0);
    if(R_FAILED(created)){App::PushErrorBox(created,"Could not open the password keyboard. Your saved location was kept."_nx);return false;}
    swkbdConfigMakePresetPassword(&keyboard);swkbdConfigSetStringLenMax(&keyboard,128);swkbdConfigSetInitialText(&keyboard,password.c_str());
    swkbdConfigSetHeaderText(&keyboard,"SMB password"_nx);
    swkbdConfigSetSubText(&keyboard,c.remember_password?"Remembered on SD without encryption"_nx:"Used until Nexus Manager closes"_nx);
    const auto guide=c.name+" - "+(c.user.empty()?"Guest":c.user);
    swkbdConfigSetGuideText(&keyboard,guide.c_str());
    char text[512]{};const auto rc=swkbdShow(&keyboard,text,sizeof(text));swkbdClose(&keyboard);
    if(R_SUCCEEDED(rc))password=text;
    memset(text,0,sizeof(text));return R_SUCCEEDED(rc);
}
void OpenSavedInstall(const std::string& name,const std::string& protocol,Purpose purpose=Purpose::Install){
    if(App::IsApplet()){Message("Open Nexus Manager in full-memory mode, or use its HOME app, to connect to a network location."_nx);return;}
    const auto saved=Load();
    const auto found=std::find_if(saved.begin(),saved.end(),[&](const auto& c){return c.name==name&&c.protocol==protocol&&nexus::network::Valid(c);});
    if(found==saved.end()){Message("This saved location changed or was removed. Reopen Install Games to refresh its shortcuts."_nx);return;}
    std::string password;
    if(found->protocol=="SMB"){
        const bool known=KnownPassword(*found,password);
        if(!known&&!found->user.empty()&&!PromptNetworkPassword(*found,password))return;
        session_passwords.Remember(*found,password);
        if(found->remember_password){const auto rc=SavePassword(*found,password);if(R_FAILED(rc)){App::PushErrorBox(rc,"Could not remember the SMB password on this SD card. The login is kept for this session. Check that the saved location has not changed and the SD card is writable, then retry."_nx);return;}}
    }
    Connect(*found,password,purpose);
}
class ConnectionForm final:public FormSidebar {
    Connection value,password_target;Purpose purpose;bool password_known{};std::string password;SidebarEntryTextInput *name{},*host{},*share{},*user{},*domain{};SidebarEntryTextBase* pass{};
    static std::string Trim(std::string s){const auto first=s.find_first_not_of(" \t\r\n");if(first==s.npos)return {};return s.substr(first,s.find_last_not_of(" \t\r\n")-first+1);}
    Connection Read()const{auto c=value;c.name=Trim(name->GetValue());c.host=Trim(host->GetValue());if(c.name.empty())c.name=c.host;c.share=share->GetValue();c.user=user->GetValue();c.domain=domain->GetValue();return c;}
    bool CurrentPassword(const Connection& c,std::string& out){
        if(password_known&&nexus::network::SameEndpoint(password_target,c)){out=password;return true;}
        password_known=KnownPassword(c,password);password_target=c;
        pass->SetValue(password_known?(password.empty()?"Blank password"_nx:"Entered"_nx):"Not entered"_nx);
        out=password;return password_known;
    }
    void BrowseConnection(){
        if(App::IsApplet()){Message("Open Nexus Manager in full-memory mode, or use its HOME app, to connect to a network location."_nx);return;}
        const auto c=Read();std::string entered;
        if(nexus::network::Valid(c)&&c.protocol=="SMB"){
            const bool known=CurrentPassword(c,entered);
            if(!known&&!c.user.empty()){
                if(!PromptNetworkPassword(c,entered))return;
                password=entered;password_target=c;password_known=true;pass->SetValue(password.empty()?"Blank password"_nx:"Entered"_nx);
            }
            if(c.remember_password&&SavedEndpoint(c)){
                const auto rc=SavePassword(c,entered);if(R_FAILED(rc)){App::PushErrorBox(rc,"Could not remember this SMB password. Your entries are still here. Check that the SD card is writable, then retry."_nx);return;}
            }
        }
        Connect(c,entered,purpose,true);
    }
public:
    explicit ConnectionForm(Connection c={},Purpose intent=Purpose::Browse):FormSidebar(intent!=Purpose::Browse?c.protocol+" connection":"Network location"_nx),value(std::move(c)),purpose(intent){
        if(purpose==Purpose::Browse)Add<SidebarEntryArray>("Protocol"_nx,SidebarEntryArray::Items{"SMB","NFS"},[this](s64& index){value.protocol=index?"NFS":"SMB";},value.protocol=="NFS"?1:0,"SMB: Windows/NAS shares. NFS: exported folders on a NAS or Linux server."_nx);
        name=Add<SidebarEntryTextInput>("Name"_nx,value.name,"Location name"_nx,"Example: Living room PC"_nx,0,64,"Optional friendly name. Leave blank to use the server address."_nx);
        host=Add<SidebarEntryTextInput>("Server"_nx,value.host,"Server address"_nx,"Hostname or IPv4 address"_nx,1,253,"Use a fixed server IP or reserve its address in your router so saved game links can reconnect."_nx);
        share=Add<SidebarEntryTextInput>("Share / export"_nx,value.share,"Share or export"_nx,"SMB: Games  |  NFS: /srv/games"_nx,1,240,"SMB can start in a subfolder, such as Games/RPG. For NFS enter the full export, or / for a server that shares its root."_nx);
        user=Add<SidebarEntryTextInput>("Username"_nx,value.user,"SMB username"_nx,"Leave empty for guest access"_nx,-1,128,"SMB only. NFS uses the server's export permissions."_nx);
        password_known=KnownPassword(value,password);password_target=value;
        pass=Add<SidebarEntryTextBase>("Password"_nx,password_known?(password.empty()?"Blank password"_nx:"Entered"_nx):"Not entered"_nx,[this]{const auto c=Read();std::string entered;CurrentPassword(c,entered);if(PromptNetworkPassword(c,entered)){password=entered;password_target=c;password_known=true;pass->SetValue(password.empty()?"Blank password"_nx:"Entered"_nx);}},"SMB login password. Enable Remember password to connect again after restarting the app."_nx);
        domain=Add<SidebarEntryTextInput>("Domain"_nx,value.domain,"SMB domain"_nx,"Optional"_nx,-1,128,"SMB only. Leave empty unless your server requires a domain."_nx);
        Add<SidebarEntryBool>("Remember password"_nx,value.remember_password,[this](bool& enabled){
            const auto before=value;value.remember_password=enabled;
            // Apply to the original saved location even if other form fields
            // are being edited; do not silently save an edited endpoint here.
            if(before.protocol=="SMB"&&SavedEndpoint(before)){
                std::string entered;const bool known=password_known&&nexus::network::SameEndpoint(password_target,before)?(entered=password,true):KnownPassword(before,entered);
                const auto rc=Save(value,known?&entered:nullptr);
                if(R_FAILED(rc)){value.remember_password=before.remember_password;enabled=before.remember_password;App::PushErrorBox(rc,"Could not update the saved password preference. Check that the SD card is writable and try again."_nx);}
            }
        },"SMB only. Stores your password on this SD card without encryption. Turn Off to remove the saved password; it can still be used until the app closes."_nx);
        Add<SidebarEntryCallback>("Find shared folders"_nx,[this]{const auto c=Read();std::string entered;CurrentPassword(c,entered);BrowseServerShares(c,entered,purpose);},false,"Ask this server for its SMB shares or NFS exports. Enter the server and any SMB login first. You can still enter a share manually."_nx);
        Add<SidebarEntryCallback>(purpose!=Purpose::Browse?"Browse "_nx+value.protocol:"Connect and browse"_nx,[this]{BrowseConnection();},false,purpose==Purpose::DirectPlay?"Choose the folder for one game and link it to HOME."_nx:purpose==Purpose::Install?"Browse NSP, NSZ, XCI or XCZ files and choose one to install to SD Card or USB Drive."_nx:"Browse this share and copy files or folders to USB. The network share is opened read-only."_nx);
        Add<SidebarEntryCallback>("Save location"_nx,[this]{const auto c=Read();std::string entered;const bool known=CurrentPassword(c,entered);const auto rc=Save(c,known?&entered:nullptr);if(R_FAILED(rc)){App::PushErrorBox(rc,"Could not save. Your entries are still here. Check the server and share fields, and that the SD card is writable. SMB needs a server address and shared folder name, for example 192.168.1.20 and Games."_nx);return;}if(known)session_passwords.Remember(c,entered);value=c;name->SetValue(c.name);host->SetValue(c.host);App::Notify("Saved "_nx+c.name+(c.protocol=="SMB"&&c.remember_password&&known?" with its login."_nx:"."));},false,"Successful connections are saved automatically. This button also saves settings before connecting. Remember password stores the SMB login on SD without encryption."_nx);
    }
};
void EditConnectionAfterFailure(const Connection& c,Purpose purpose){App::Push<ConnectionForm>(c,purpose);}
void BrowseServerShares(Connection c,const std::string& password,Purpose purpose){
    nexus::updates::StopStartupCheck();
    auto session=std::make_shared<Session>();auto shares=std::make_shared<std::vector<std::string>>();auto detail=std::make_shared<std::string>();
    App::Push<ProgressBox>(0,"Finding shared folders"_nx,c.host,[=](ProgressBox* p)->Result{
        R_TRY(p->ShouldExitResult());R_TRY(session->Open(detail.get()));return nexusapp::ListNetworkShares(p,c,password,*shares,*detail);
    },[=](Result rc){
        if(R_FAILED(rc) && c.protocol!="NFS"){App::Push<ConnectionForm>(c,purpose);App::PushErrorBox(rc,detail->empty()?"Could not list folders. Enter the shared folder and login manually, or use Find shared folders after entering your login."_nx:*detail);return;}
        auto menu=std::make_unique<Sidebar>(c.protocol+" folders",c.host,Sidebar::Side::RIGHT,1280.f);
        if(c.protocol=="NFS" && std::find(shares->begin(),shares->end(),"/")==shares->end())
            menu->Add<SidebarEntryCallback>("Browse NFS root"_nx,[=]{auto root=c;root.share="/";Connect(root,password,purpose);},"Try the NFSv4 root on servers that do not advertise exports."_nx);
        for(const auto& share:*shares)menu->Add<SidebarEntryCallback>(share,[=]{auto selected=c;selected.share=share;selected.name=c.host+" "+share;
            for(auto& ch:selected.name)if(ch=='['||ch==']'||ch=='='||ch==';')ch=' ';
            if(selected.name.size()>64)selected.name=c.host;
            Connect(selected,password,purpose);
        },"Connect and browse. Successful connections and your Remember password preference are saved on SD."_nx);
        if(shares->empty())menu->Add<SidebarEntryCallback>("No advertised folders"_nx,[detail]{Message(*detail);});
        menu->Add<SidebarEntryCallback>("Enter share / login manually"_nx,[=]{App::Push<ConnectionForm>(c,purpose);});App::Push(std::move(menu));
    },ProgressBoxOption::None,nexus::safety::Operation::ReadOnly);
}
void DiscoverNetwork(Purpose purpose,const std::string& protocol){
    nexus::updates::StopStartupCheck();
    auto session=std::make_shared<Session>();auto servers=std::make_shared<std::vector<nexusapp::SmbServer>>();auto detail=std::make_shared<std::string>();
    App::Push<ProgressBox>(0,"Find network servers"_nx,"Scanning the full connected subnet"_nx,[=](ProgressBox* p)->Result{
        R_TRY(p->ShouldExitResult());R_UNLESS(nexus::transfer::Active()==nexus::transfer::Mode::Off,nexus::Unavailable);R_TRY(session->Open(detail.get()));return nexusapp::DiscoverNetworkServers(p,*servers,*detail,protocol);
    },[=](Result rc){
        if(R_FAILED(rc)){App::PushErrorBox(rc,detail->empty()?"Discovery stopped. Check Wi-Fi or enter the server manually."_nx:*detail);return;}
        auto results=std::make_unique<Sidebar>("Network servers"_nx,"Choose a server to find its shared folders"_nx,Sidebar::Side::RIGHT,1280.f);
        for(const auto& server:*servers)results->Add<SidebarEntryCallback>(server.label,[=]{Connection c;c.protocol=server.protocol;c.name=server.address;c.host=server.address;BrowseServerShares(c,"",purpose);},"List shared folders. If the server requires a login, enter it on the connection screen."_nx);
        if(servers->empty())results->Add<SidebarEntryCallback>("No servers found"_nx,[detail]{Message(*detail);});
        results->Add<SidebarEntryCallback>("Scan details"_nx,[detail]{Message(*detail);});
        results->Add<SidebarEntryCallback>("Enter server manually"_nx,[=]{Connection c;if(!protocol.empty())c.protocol=protocol;App::Push<ConnectionForm>(c,purpose);});App::Push(std::move(results));
    },ProgressBoxOption::None,nexus::safety::Operation::ReadOnly);
}
class NetworkLocationsSidebar final:public Sidebar {
    const std::string protocol_;const Purpose purpose_;bool focused_once{};
    void Populate(){
    const auto protocol=protocol_;const auto purpose=purpose_;auto* menu=this;
    menu->Add<SidebarEntryCallback>(protocol.empty()?"Scan for SMB and NFS servers"_nx:"Scan for "_nx+protocol+" servers"_nx,[=]{DiscoverNetwork(purpose,protocol);},"Scan the entire connected IPv4 subnet. Press B to stop and use the servers found so far."_nx);
    if(protocol.empty() || protocol=="SMB")menu->Add<SidebarEntryCallback>("Add SMB location"_nx,[=]{Connection c;c.protocol="SMB";App::Push<ConnectionForm>(c,purpose);});
    if(protocol.empty() || protocol=="NFS")menu->Add<SidebarEntryCallback>("Add NFS location"_nx,[=]{Connection c;c.protocol="NFS";App::Push<ConnectionForm>(c,purpose);});
    for(const auto& c:Load())if((protocol.empty()||c.protocol==protocol)&&nexus::network::Valid(c)){
        auto* row=menu->Add<SidebarEntryCallback>("["+c.protocol+"] "+c.name,[c,purpose]{OpenSavedInstall(c.name,c.protocol,purpose);},"A opens directly with your saved login. X edits or forgets this location."_nx);
        row->SetAction(Button::X,Action{"Edit"_nx,[c,purpose]{
            auto actions=std::make_unique<Sidebar>(c.name,Sidebar::Side::RIGHT);
            actions->Add<SidebarEntryCallback>("Edit connection"_nx,[=]{App::Push<ConnectionForm>(c,purpose);},true);
            actions->Add<SidebarEntryCallback>("Forget location"_nx,[c]{App::Push<OptionBox>("Forget "_nx+c.name+" and its saved login? Server files are kept."_nx,"Cancel"_nx,"Forget"_nx,0,[c](auto choice){if(choice&&*choice==1){if(R_SUCCEEDED(Forget(c)))App::Notify("Location forgotten."_nx);else Message("Could not remove the saved connection from SD."_nx);}});},true);App::Push(std::move(actions));
        }});
    }
    }
public:
    NetworkLocationsSidebar(const std::string& protocol,Purpose purpose):Sidebar(protocol.empty()?"SMB / NFS":"Browse "_nx+protocol,"Saved servers open directly. New connections are remembered on SD."_nx,Sidebar::Side::RIGHT,1280.f),protocol_(protocol),purpose_(purpose){Populate();}
    void OnFocusGained() noexcept override {
        // Saving keeps the form alive. Reload once the user returns to this
        // list so new/edited/forgotten locations appear without a manual refresh.
        if(focused_once){ClearEntries();Populate();}
        focused_once=true;Sidebar::OnFocusGained();
    }
};
void Locations(const std::string& protocol,Purpose purpose){
    if(App::IsApplet()){Message("Open Nexus Manager in full-memory mode (hold R while starting a game), or use its HOME app, to browse network locations."_nx);return;}
    App::Push<NetworkLocationsSidebar>(protocol,purpose);
}
}
#include "paired_network_explorer.inc"
void DisplayDirectPlaySources(){
    if(App::IsApplet()){Message("Open Nexus Manager from HOME to link a game."_nx);return;}
    auto menu=std::make_unique<Sidebar>("Direct Play"_nx,"Where is your game folder?"_nx,Sidebar::Side::RIGHT,1280.f);
    menu->Add<SidebarEntryCallback>("USB"_nx,[]{
        auto session=std::make_shared<Session>();
        session->name="USB";session->protocol="USB";
        nexus::Client usb;nexus::Status status{};const auto rc=usb.Query(status);
        if(R_FAILED(rc) || !status.Available()){Message("Connect your game USB drive, then choose USB again."_nx);return;}
        session->usb_generation=status.generation;BrowseGameFolders(session,"/",{});
    },"Play from a folder on the connected USB drive."_nx);
#ifdef NEXUS_NETWORK_DIRECT_PLAY
    menu->Add<SidebarEntryCallback>("SD Card"_nx,[]{
        auto session=std::make_shared<Session>();
        session->protocol="SD";session->connection.protocol="SD";session->name="SD Card"_nx;
        session->mount=fs::FsPath("sdmc:/");BrowseGameFolders(session,"/",{});
    },"Your game files stay on the SD card. Keep the USB drive with your HOME links connected."_nx);
    for(const std::string protocol:{"SMB","NFS"}){
        menu->Add<SidebarEntryCallback>(protocol,[protocol]{Locations(protocol,Purpose::DirectPlay);},
            "Choose a saved server or add one. Keep its address fixed and the USB drive with your HOME links connected."_nx);
    }
#endif
    App::Push(std::move(menu));
}
void DisplayNetworkLocations(){Locations({},Purpose::Browse);}
void DisplayNetworkInstallLocations(const std::string& protocol){
    if(!protocol.empty()&&protocol!="SMB"&&protocol!="NFS"){Message("Choose SMB or NFS."_nx);return;}
    Locations(protocol,Purpose::Install);
}
void AddNetworkInstallShortcuts(ui::Sidebar& menu){
    size_t count{};
    for(const auto& c:Load()){
        if(!nexus::network::Valid(c))continue;
        if(count++>=64)break;
        menu.Add<SidebarEntryCallback>("["+c.protocol+"] "+c.name,
            [name=c.name,protocol=c.protocol]{OpenSavedInstall(name,protocol);},false,
            "Open this saved network location. Choose a game file, then install to SD Card or USB Drive."_nx);
    }
}
}
