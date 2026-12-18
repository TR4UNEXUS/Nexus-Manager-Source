// SPDX-License-Identifier: GPL-3.0-or-later
// Included inside sphaira::devoptab to reuse the console's saved mounts and Direct Play scanner.
#ifdef NEXUS_NETWORK_DIRECT_PLAY
namespace {
struct NetworkReview {
    std::string nonce, profile;
    u64 generation{};
    DirectLibrary games;
};
std::mutex explorer_mutex;
std::shared_ptr<const NetworkReview> reviewed_games;
std::string report_nonce, report_body;
u64 explorer_session{};
constexpr size_t MaxExplorerReport=4*1024*1024;

std::string ProfileKey(const Connection& c){
    Sha256Context ctx;sha256ContextCreate(&ctx);
    for(const auto* field:{&c.name,&c.protocol,&c.host,&c.share,&c.user,&c.domain})
        sha256ContextUpdate(&ctx,field->c_str(),field->size()+1);
    unsigned char hash[32];sha256ContextGetHash(&ctx,hash);return netplay::Hex(hash);
}
std::string ReportField(std::string s){
    for(auto& c:s)if(static_cast<unsigned char>(c)<32 || c==127)c=' ';
    return s;
}
Result NetworkAction(ProgressBox* p,std::string_view op,std::string_view arg,const std::string& nonce,
                     u64 epoch,u64 generation,std::string& body,std::string& detail){
    if(op=="NASFINISH"){
        detail="Reconnect to refresh the Switch library."_nx;
        R_UNLESS(arg.empty(),nexus::Invalid);
        return sphaira::nexusapp::exchange::PrepareConnection(p,generation);
    }
    const auto profiles=Load();
    if(op=="NASROOTS"){
        for(const auto& c:profiles)if(nexus::network::Valid(c))
            body+="P\t"+ProfileKey(c)+"\t"+c.protocol+"\t"+c.name+"\n";
        return 0;
    }
    std::shared_ptr<const NetworkReview> review;
    std::string profile,path;
    u64 app{};
    nexus::pcscan::Plan plan;
    bool sd_links=op=="NASLINK" && arg.size()==52 && arg.ends_with("|SD");
    if(sd_links)arg.remove_suffix(3);
    if(op=="NASPLAN"){
        detail="The PC sent an invalid game list. Check the folder and scan again."_nx;
        R_UNLESS(plan.Parse(arg),nexus::Invalid);
        plan.nonce=nonce;profile=plan.profile;app=plan.app;sd_links=plan.sd;
        if(sd_links)R_UNLESS(nexus::sdnet::Supported(),nexus::Unavailable);
    }else if(op=="NASLINK"){
        detail="The selection has expired. Scan the game folder again."_nx;
        R_UNLESS(arg.size()==49 && arg[32]=='|',nexus::Invalid);
        const auto field=arg.substr(33);
        const auto parsed=std::from_chars(field.data(),field.data()+field.size(),app,16);
        R_UNLESS(parsed.ec==std::errc{} && parsed.ptr==field.data()+field.size(),nexus::Invalid);
        {std::scoped_lock lock(explorer_mutex);review=reviewed_games;}
        R_UNLESS(review && review->nonce==arg.substr(0,32) && review->games.games.contains(app),nexus::Invalid);
        detail="Connect the USB drive that holds your HOME links, reconnect PC Manager, then scan again."_nx;
        if(sd_links){
            detail="Install the microSD network Direct Play firmware and restart the Switch."_nx;
            R_UNLESS(nexus::sdnet::Supported(),nexus::Unavailable);
        }else R_UNLESS(generation && generation==review->generation,nexus::Unavailable);
        profile=review->profile;
    }else{
        R_UNLESS((op=="NASDIR" || op=="NASDIR2" || op=="NASCONVERT" || op=="NASSCAN") && arg.size()>=65,nexus::Invalid);
        profile=arg.substr(0,64);path=arg.substr(64);
        R_UNLESS(Canonical(path),nexus::Invalid);
    }
    detail="This saved server has changed. Open the explorer again."_nx;
    const auto found=std::find_if(profiles.begin(),profiles.end(),[&](const auto& c){
        return nexus::network::Valid(c) && ProfileKey(c)==profile;
    });
    R_UNLESS(found!=profiles.end(),nexus::Invalid);
    const auto& c=*found;
    auto session=std::make_shared<Session>();session->connection=c;session->name=c.name;
    session->protocol=c.protocol;session->purpose=Purpose::DirectPlay;session->paired_explorer=true;
    std::string password;
    if(c.protocol=="SMB" && !c.user.empty()){
        detail="Open this SMB location on the Switch and save its password first."_nx;
        R_UNLESS(ReadSavedPassword(c,password),nexus::Invalid);
    }
    R_TRY(p->ShouldExitResult());
    R_TRY(session->Open(&detail));
    R_TRY(MountLocation(session,c,password,detail));
    if(op=="NASLINK" || op=="NASPLAN"){
        detail="Reconnect the drive for your HOME links, or choose microSD."_nx;
        nexus::Client usb;if(sd_links)generation=0;else R_TRY(usb.Check(generation));
        session->usb_generation=generation;
        CopyIO io(session,p,generation);R_TRY(io.Check());
        if(op=="NASPLAN"){
            const auto root=nexus::network::StartFolder(c);
            R_UNLESS(Canonical(root),nexus::Invalid);
            for(auto& file:plan.parts){
                R_TRY(p->ShouldExitResult());
                if(root!="/")file.path=root+file.path;
                detail=std::string("Choose the same folder on both devices. This file is missing or a different size."_nx)+"\n"+Leaf(file.path);
                R_UNLESS(Canonical(file.path),nexus::Invalid);
                Entry actual;bool exists{};
                R_TRY(io.Stat(false,file.path,actual,exists));
                R_UNLESS(exists && !actual.directory && actual.size==file.size,nexus::Invalid);
            }
            return LinkRemoteParts(session,io,p,plan.parts,app,detail,sd_links,&plan);
        }
        const auto& game=review->games.games.at(app);
        return LinkRemoteParts(session,io,p,game.CurrentPackages(),app,detail,sd_links);
    }
    const auto root=nexus::network::StartFolder(c);
    if(root!="/")path=path=="/"?root:root+path;
    R_UNLESS(Canonical(path),nexus::Invalid);
    detail="Could not read this folder. Check the saved share and the server connection."_nx;
    if(op=="NASCONVERT"){
        CopyIO io(session,p);Entry item;bool exists{};
        R_TRY(io.Stat(false,path,item,exists));R_UNLESS(exists,nexus::Unavailable);
        return ConvertOnNas(session,p,item,detail);
    }
    if(op=="NASDIR" || op=="NASDIR2"){
        const bool full=op=="NASDIR2";
        CopyIO io(session,p);std::vector<std::string> names;R_TRY(io.List(false,path,names));
        std::sort(names.begin(),names.end());
        for(const auto& name:names){
            const auto child=Child(path,name);
            if(!Canonical(child) || Parent(child)!=path || name.empty() || name=="." || name==".." || ReportField(name)!=name ||
               (!full && nexus::direct_play::SkipDirectory(name,false,false)))continue;
            Entry entry;bool exists{};auto rc=io.Stat(false,child,entry,exists);
            if(rc==nexus::Invalid)continue;
            R_TRY(rc);
            if(full && exists)body+=(entry.directory?"D\t":"F\t")+name+"\t"+std::to_string(entry.directory?0:entry.size)+"\n";
            else if(exists && entry.directory)body+="D\t"+name+"\n";
            else if(exists && nexus::package::Supported(child))body+="F\t"+name+"\n";
            R_UNLESS(body.size()<MaxExplorerReport,nexus::Invalid);
        }
        return 0;
    }
    auto next=std::make_shared<NetworkReview>();
    next->nonce=nonce;next->profile=profile;next->generation=generation;
    R_TRY(ReadDirectFolder(session,path,p,next->games,detail));
    for(const auto& [id,game]:next->games.games){
        char key[17];std::snprintf(key,sizeof(key),"%016llX",static_cast<unsigned long long>(id));
        body+="G\t"+std::string(key)+"\t"+ReportField(game.name)+"\t"+ReportField(PartSummary(game))+"\n";
    }
    for(const auto& issue:next->games.skipped)body+="S\t"+ReportField(issue)+"\n";
    R_UNLESS(body.size()<MaxExplorerReport,nexus::Invalid);
    {std::scoped_lock lock(explorer_mutex);R_UNLESS(epoch==explorer_session,nexus::Unavailable);reviewed_games=std::move(next);}
    return 0;
}
}
bool PairedNetworkAvailable(){return true;}
bool PairedNetworkSdAvailable(){return nexus::sdnet::Supported();}
void ClearPairedNetwork(){
    nexus::pcscan::mailbox.Disconnect();
    std::scoped_lock lock(explorer_mutex);++explorer_session;reviewed_games.reset();report_nonce.clear();report_body.clear();
}
std::string NetworkReport(std::string_view nonce){
    std::scoped_lock lock(explorer_mutex);return nonce==report_nonce?report_body:std::string{};
}
Result RunNetworkExplorer(ProgressBox* p,const std::string& request,u64 generation,std::string& detail){
    auto split=request.find('|',33);R_UNLESS(split!=request.npos,nexus::Invalid);
    const auto nonce=request.substr(0,32);const auto op=request.substr(33,split-33);
    u64 epoch;{std::scoped_lock lock(explorer_mutex);epoch=explorer_session;}
    std::string body="OK\n";detail="Could not complete this network request."_nx;
    auto rc=NetworkAction(p,op,std::string_view(request).substr(split+1),nonce,epoch,generation,body,detail);
    if(R_FAILED(rc))body="E\t"+ReportField(detail)+"\n";
    {std::scoped_lock lock(explorer_mutex);if(epoch==explorer_session){report_body=std::move(body);report_nonce=nonce;}}
    return rc;
}
#else
bool PairedNetworkAvailable(){return false;}
bool PairedNetworkSdAvailable(){return false;}
void ClearPairedNetwork(){}
std::string NetworkReport(std::string_view){return {};}
Result RunNetworkExplorer(ui::ProgressBox*,const std::string&,u64,std::string&){return nexus::Unavailable;}
#endif
