#include "nexus/direct_upload.hpp"
#include "nexus/shared_library_format.hpp"
#include "nexus/library_exchange.hpp"
#include "defines.hpp"
#include "nexus/direct_play_request.hpp"
#include "nexus/file_manager_core.hpp"
#include "nexus/nx_Client.hpp"
#include <array>
#include <charconv>
#include <memory>

namespace nexus::directupload {
sphaira::nexusapp::exchange::PairedRemoval<Link> links;
namespace {
bool Missing(Result rc){return rc==MAKERESULT(140,205)||rc==MAKERESULT(2,1);}
bool EnsureDirectory(Client& usb,u64 gen,const std::string& path){
    Info info{};const auto rc=usb.Stat(gen,path,info);
    return Missing(rc)?R_SUCCEEDED(usb.CreateDirectory(gen,path)):R_SUCCEEDED(rc)&&info.directory;
}
std::string Hex(const u8* bytes,size_t count){
    constexpr char digits[]="0123456789abcdef";std::string out;out.reserve(count*2);
    while(count--){const auto b=*bytes++;out+=digits[b>>4];out+=digits[b&15];}return out;
}
bool Receive(Client& usb,u64 gen,const std::string& dest,std::string_view hash,u64 size,const wifi::Read& read,const wifi::Send& send){
    auto reply=[&](std::string_view line){return send(line.data(),line.size());};
    Info info{};auto rc=usb.Stat(gen,dest,info);bool existing=R_SUCCEEDED(rc);
    if(!existing&&!Missing(rc))return false;
    if(existing&&(info.directory||info.size!=size))return reply("CONFLICT\n");
    std::array<u8,16> nonce{};randomGet(nonce.data(),nonce.size());
    const auto tmp=files::Parent(dest)+"/.nexus-fm-"+Hex(nonce.data(),nonce.size());
    bool owned=false;
    ON_SCOPE_EXIT(if(owned)usb.DeleteFileManagerEntry(gen,tmp,size,false,tmp));
    if(!existing){
        Space space{};if(R_FAILED(usb.GetSpace(gen,space))||space.free<size)return reply("SPACE\n");
        if(!Missing(usb.Stat(gen,tmp,info))||R_FAILED(usb.CreateFile(gen,tmp,size)))return false;
        owned=true;
    }
    if(!reply(existing?"CHECKING\n":"READY\n"))return false;
    Sha256Context ctx{};sha256ContextCreate(&ctx);
    auto buffer=std::make_unique<u8[]>(256*1024);
    for(u64 offset=0;offset<size;){
        size_t count=std::min<u64>(256*1024,size-offset);
        if(existing){
            u64 got{};if(R_FAILED(usb.Read(gen,dest,offset,buffer.get(),count,got))||got!=count)return false;
        }else{
            size_t filled=0;
            while(filled<count){int got=read(buffer.get()+filled,count-filled);if(got<=0||size_t(got)>count-filled)return false;filled+=got;}
            if(R_FAILED(usb.Write(gen,tmp,offset,buffer.get(),count)))return false;
        }
        sha256ContextUpdate(&ctx,buffer.get(),count);offset+=count;
    }
    std::array<u8,32> actual{};sha256ContextGetHash(&ctx,actual.data());
    if(Hex(actual.data(),actual.size())!=hash)return reply(existing?"CONFLICT\n":"HASH\n");
    if(!existing){
        if(R_FAILED(usb.Flush(gen))||R_FAILED(usb.RenameNew(gen,tmp,dest)))return false;
        owned=false;if(R_FAILED(usb.Flush(gen)))return false;
    }
    return reply("OK\n");
}
bool Parents(Client& usb,u64 gen,const std::string& dest){
    for(size_t at=dest.find('/',1);at!=dest.npos;at=dest.find('/',at+1))
        if(!EnsureDirectory(usb,gen,dest.substr(0,at)))return false;
    return true;
}
}
bool Transfer(std::string_view op,std::string_view path,u64 size,u64 gen,const wifi::Read& read,const wifi::Send& send){
    auto reply=[&](std::string_view line){return send(line.data(),line.size());};
    if(op=="DIRECTSTATUS")return size==0&&reply(links.Status(path)+"\n");
    if(!gen||links.Busy())return false;
    if(op=="INDEXFILE"){
        if(!size||size>sharedlibrary::MaxIndex||path.size()!=64+1+28||path[64]!='/'||
           !directplay::Hex(path.substr(0,64))||!sharedlibrary::Revision(path.substr(65))||
           path.substr(0,8)!=path.substr(65+16,8))return false;
        Client usb;std::string dest="/NexusLibrary/"+std::string(path.substr(65));
        if(R_FAILED(usb.Check(gen))||!Parents(usb,gen,dest))return false;
        return Receive(usb,gen,dest,path.substr(0,64),size,read,send);
    }
    if(op=="MODFILE" || op=="MODAPPLY"){
        if(path.size()<51 || path[16]!='/' || path[49]!='/' || !directplay::Hex(path.substr(17,32)))return false;
        u64 game{};
        if(!sharedlibrary::Title(path.substr(0,16),game)||!sphaira::nexusapp::exchange::IsModGame(game))return reply("TITLE\n");
        const std::string root="/NexusMods/"+std::string(path.substr(17,32))+"/atmosphere";
        auto id=files::Fold(std::string(path.substr(0,16)));path.remove_prefix(50);
        if(op=="MODAPPLY")return !size && links.Start(path,{root,game,gen,true}) && reply("ACCEPTED\n");
        if(path.size()<67 || path[64]!='/' || !directplay::Hex(path.substr(0,64)) ||
           !sharedlibrary::ModPath(path.substr(65)) || size>files::MaxBytes)return false;
        auto dest=root+"/contents/"+id+"/"+std::string(path.substr(65));
        if(!files::Canonical(dest))return false;
        Client usb;if(R_FAILED(usb.Check(gen))||!Parents(usb,gen,dest))return false;
        return Receive(usb,gen,dest,path.substr(0,64),size,read,send);
    }
    // The family and folder are bound together. Each request can create one package under /Games.
    auto slash=path.find('/');
    if(slash!=16||!directplay::Hex(path.substr(0,slash)))return false;
    auto familyText=path.substr(0,slash);u64 family{};
    if(std::from_chars(familyText.data(),familyText.end(),family,16).ec!=std::errc{}||!family)return false;
    path.remove_prefix(slash+1);slash=path.find('/');
    if(slash==path.npos)return false;
    auto leaf=path.substr(0,slash);
    std::string folder="/Games/"+std::string(leaf);
    if(!leaf.ends_with(" ["+std::string(familyText)+"]")||!directplay::SafePath(folder)||!files::Canonical(folder))return false;
    path.remove_prefix(slash+1);
    if(op=="DIRECTLINK")return !size&&links.Start(path,{folder,family,gen})&&reply("ACCEPTED\n");
    if(op!="DIRECTFILE"||!size||size>files::MaxBytes)return false;
    slash=path.find('/');
    if(slash!=64||!directplay::Hex(path.substr(0,64)))return false;
    const auto hash=path.substr(0,64),name=path.substr(slash+1);
    const auto dest=folder+"/"+std::string(name);
    if(name.find('/')!=name.npos||!(name.ends_with(".nsp")||name.ends_with(".xci"))||
       !directplay::SafePath(dest)||!files::Canonical(dest))return false;
    Client usb;if(R_FAILED(usb.Check(gen))||!EnsureDirectory(usb,gen,"/Games")||!EnsureDirectory(usb,gen,folder))return false;
    return Receive(usb,gen,dest,hash,size,read,send);
}
}
