// Included by network_locations.cpp when Network Direct Play is enabled.
bool NetworkPlayable(const std::string& path) {
    const auto kind=nexus::package::Classify(path);
    return kind==nexus::package::Kind::Nsp || kind==nexus::package::Kind::Xci;
}

Result NetworkGameParts(CopyIO& io,const Entry& selected,std::vector<Entry>& parts,std::string& detail) {
    if(!selected.directory){parts.push_back(selected);return 0;}
    struct ChildEntry { std::string name; u64 size; unsigned directory; };
    std::vector<std::string> paths;
    std::map<std::string,Entry> packages;
    detail="Could not read the whole game folder. Check that the source is connected and accessible."_nx;
    R_TRY(nexus::linked_folder::Collect<ChildEntry>(selected.path,paths,nexus::Invalid,
        [&](const std::string& dir,std::vector<ChildEntry>& items)->Result{
            std::vector<std::string> names;
            R_TRY(io.List(false,dir,names));
            for(const auto& name:names){
                if(nexus::linked_folder::Excluded(name))continue;
                const auto path=Child(dir,name);
                Entry entry;bool exists{};
                R_TRY(io.Stat(false,path,entry,exists));
                R_UNLESS(exists,nexus::Unavailable);
                if(!entry.directory && nexus::package::SplitPart(path)){
                    detail=std::string("This game folder contains a split package. Use a complete NSP or XCI to link all its parts."_nx)+"\n"+name;
                    return nexus::Invalid;
                }
                items.push_back({name,entry.size,entry.directory?1u:0u});
                if(!entry.directory && nexus::package::Supported(path)){
                    R_UNLESS(packages.size()<nexus::linked_folder::MaxSourcePaths,nexus::Invalid);
                    packages.emplace(path,entry);
                }
            }
            return 0;
        },[&]{return io.Check();},nexus::linked_folder::FolderSource::Network));
    std::set<std::string> playable;
    for(const auto& path:paths)if(NetworkPlayable(path))playable.insert(Fold(path));
    for(const auto& path:paths){
        if(NetworkPlayable(path)){parts.push_back(packages.at(path));continue;}
        if(!playable.contains(Fold(nexus::linked_folder::LinkPath(path)))){
            detail=std::string("This folder includes a compressed package. Prepare its NSP or XCI before linking the folder, or use Install for this file."_nx)+"\n"+Leaf(path);
            return nexus::Invalid;
        }
    }
    if(parts.empty()){
        detail="No NSP or XCI found. Open the folder for one game. Its files can sit together or under Base, Updates and DLC."_nx;
        return nexus::Invalid;
    }
    return 0;
}

Result SaveNetworkRoute(const netplay::Route& route,const std::string& key) {
    R_TRY(fs::FsNativeSd().CreateDirectoryRecursively("/config/nexusmanager/netplay"));
    const auto record=std::string(netplay::Directory)+"/"+key+".link";
    if(auto f=std::fopen(record.c_str(),"rb")){
        netplay::Route previous{};
        const bool match=std::fread(&previous,1,sizeof(previous),f)==sizeof(previous) &&
            std::fgetc(f)==EOF && !std::ferror(f) && !std::memcmp(&route,&previous,sizeof(route));
        std::fclose(f);R_UNLESS(match,nexus::Invalid);return 0;
    }
    const auto tmp=record+".tmp";
    auto writer=std::fopen(tmp.c_str(),"wb");R_UNLESS(writer,IoError);
    bool ok=std::fwrite(&route,1,sizeof(route),writer)==sizeof(route);
    if(std::fclose(writer)!=0)ok=false;
    if(!ok || std::rename(tmp.c_str(),record.c_str())){std::remove(tmp.c_str());return IoError;}
    return 0;
}

Result PrepareNetworkPart(CopyIO& io,nexus::Client& usb,u64 generation,Service& reader,const Connection& c,
                          const Entry& item,std::string& alias,std::string& detail,bool sd_links,const nexus::pcscan::Digest* expected=nullptr) {
    const auto filename="\n"+Leaf(item.path);
    detail="Could not read this game file from the selected location."_nx+filename;
    netplay::Route route{};
    const bool sd=c.protocol=="SD";
    route.version=sd?2:1;route.nfs=sd?2:c.protocol=="NFS";route.size=item.size;
    R_UNLESS((sd || (netplay::Set(route.host,c.host) && netplay::Set(route.profile,c.name) && netplay::Set(route.user,c.user) &&
        netplay::Set(route.domain,c.domain) && netplay::Set(route.share,c.share))) && netplay::Set(route.path,item.path) && netplay::Sane(route),nexus::Invalid);
    Sha256Context ctx;sha256ContextCreate(&ctx);
    auto add=[&](const void* data,size_t n){sha256ContextUpdate(&ctx,data,n);};
    Result rc=0;
    const bool sampled=netplay::Fingerprint(route.size,[&](auto off,auto data,auto n){
        rc=nexus::direct_play::ReadSample([&](u64 at,void* dst,u64 count,u64& got){
            return io.Read(false,item.path,at,dst,count,got);
        },off,data,n,IoError);
        return R_SUCCEEDED(rc);
    },add);
    io.EndRead();
    R_TRY(rc);R_UNLESS(sampled,IoError);
    sha256ContextGetHash(&ctx,route.fingerprint);
    if(expected && std::memcmp(expected->data(),route.fingerprint,expected->size())){
        detail="The PC and Switch found different files. Choose the same server folder on both devices."_nx+filename;
        return nexus::Invalid;
    }
    unsigned char id[32];sha256CalculateHash(id,&route,sizeof(route));
    const auto key=netplay::Hex(id);
    detail="Could not save the game link on the microSD."_nx+filename;
    R_TRY(SaveNetworkRoute(route,key));
    detail=(sd?"The reader could not open the SD game link. Use the matching Direct Play update."_nx:
        "The network reader could not reopen the saved location. Check its saved address and login."_nx)+filename;
    R_TRY(serviceDispatchIn(&reader,2,id));
    alias=std::string(netplay::Prefix)+key+(nexus::package::Classify(item.path)==nexus::package::Kind::Xci?".xci":".nsp");
    if(sd_links){
        detail="The network reader could not verify this file. Check the server address and try again."_nx+filename;
        u64 length{};R_TRY(serviceDispatchInOut(&reader,0,id,length));R_UNLESS(length==route.size,nexus::Invalid);
        nexus_sdnet::Member member{};u8 unused[16]{};
        R_UNLESS(nexus_sdnet::Make(member,alias.c_str(),unused,length,0,length),nexus::Invalid);
        sha256ContextCreate(&ctx);
        const bool readable=netplay::Fingerprint(length,[&](auto off,auto data,auto count){
            rc=nexus::sdnet::Read(member,off,data,count);return R_SUCCEEDED(rc);
        },add);
        R_TRY(rc);R_UNLESS(readable,IoError);unsigned char actual[32];sha256ContextGetHash(&ctx,actual);
        R_UNLESS(!std::memcmp(actual,route.fingerprint,sizeof(actual)),nexus::Invalid);
        return 0;
    }
    detail=(sd?"The firmware could not read this game from SD. Keep the SD card and USB drive connected."_nx:
        "The firmware could not read the game from the server. Keep the server and USB drive connected."_nx)+filename;
    nexus::Info info{};R_TRY(usb.Stat(generation,alias,info));R_UNLESS(info.size==route.size,nexus::Invalid);
    sha256ContextCreate(&ctx);
    const bool readable=netplay::Fingerprint(route.size,[&](auto off,auto data,auto n){
        rc=nexus::direct_play::ReadSample([&](u64 at,void* dst,u64 count,u64& got){
            return usb.Read(generation,alias,at,dst,count,got);
        },off,data,n,IoError);
        return R_SUCCEEDED(rc);
    },add);
    nexus::Log("network-link-reader-check",rc,route.nfs);
    R_TRY(rc);R_UNLESS(readable,IoError);
    unsigned char actual[32];sha256ContextGetHash(&ctx,actual);
    R_UNLESS(!std::memcmp(actual,route.fingerprint,sizeof(actual)),nexus::Invalid);
    return 0;
}

Result LinkRemoteParts(SessionPtr session,CopyIO& io,ProgressBox* p,const std::vector<Entry>& parts,u64 expected_app,std::string& detail,bool sd_links=false,nexus::pcscan::Plan* plan=nullptr){
    if(parts.size()>nexus::directplay::MaxPackages){
        detail="Too many files for one game. Direct Play supports up to "_nx+std::to_string(nexus::directplay::MaxPackages)+" packages, including the base, update and DLC."_nx;
        return nexus::Invalid;
    }
    const auto& c=session->connection;
    detail="The Network Direct Play firmware and network reader must both be running."_nx;
    const auto name=smEncodeName("nx:nplay");
    u8 present=0;
    R_TRY(hosversionAtLeast(12,0,0)?tipcDispatchInOut(smGetServiceSessionTipc(),65100,name,present)
                                  :serviceDispatchInOut(smGetServiceSession(),65100,name,present));
    R_UNLESS(present,nexus::Unavailable);
    Service reader{};R_TRY(smGetService(&reader,"nx:nplay"));ON_SCOPE_EXIT(serviceClose(&reader));
    nexus::Client usb;nexus::Status status{};
    if(sd_links){
        detail="The microSD network reader is unavailable. Install the matching Direct Play firmware and restart the Switch."_nx;
        R_UNLESS(c.protocol=="SMB" || c.protocol=="NFS",nexus::Unavailable);
        R_UNLESS(nexus::sdnet::Supported(),nexus::Unavailable);
    }else {
        detail="Connect the USB drive that holds your game links."_nx;
        R_TRY(usb.Query(status));
        R_UNLESS(status.Available(),nexus::Unavailable);
    }
    if(c.protocol=="SMB" && !c.user.empty()){
        std::string pass;detail="Save this SMB location and its password before linking the game."_nx;
        R_UNLESS(ReadSavedPassword(c,pass),nexus::Invalid);
    }
    std::vector<std::string> aliases;
    for(const auto& part:parts){
        R_TRY(p->ShouldExitResult());
        p->NewTransfer("Checking game file "_nx+std::to_string(aliases.size()+1)+" / "+std::to_string(parts.size())).SetProgressNote(Leaf(part.path));
        std::string alias;
        R_TRY(PrepareNetworkPart(io,usb,status.generation,reader,c,part,alias,detail,sd_links,plan?&plan->fingerprints[aliases.size()]:nullptr));
        if(plan)plan->aliases.emplace(alias,aliases.size());
        aliases.push_back(std::move(alias));
    }
    p->NewTransfer("Adding game to HOME"_nx);
    if(sd_links){
        std::vector<std::unique_ptr<DirectScanSource>> readers;std::vector<yati::LinkedPackageSource> packages;
        for(size_t i=0;i<parts.size();i++){
            readers.emplace_back(std::make_unique<DirectScanSource>(io,parts[i],false));
            packages.push_back({readers.back().get(),aliases[i],parts[i].size});
        }
        R_UNLESS(!packages.empty(),nexus::Invalid);
        yati::ConfigOverride config{};config.nexus_target=nexus::Target::Sd;config.network_sd_links=true;config.pc_scan=plan;
        config.linked_usb_package=packages.front().path;config.linked_usb_package_size=packages.front().size;
        config.reuse_existing_usb_only=true;config.quick_link=true;
        nexus::install::Diagnostic diag{};config.diagnostic=&diag;
        const auto rc=yati::LinkUsbPackageSet(p,packages,config,expected_app);
        detail=R_FAILED(rc)?(diag.text.empty()?"Could not create this game's microSD link."_nx:diag.text):
            "Game linked or already on HOME. Keep the server online while playing."_nx;
        return rc;
    }
    return nexusapp::LinkUsbPackages(p,status.generation,aliases,detail,expected_app,true);
}

void PickNetworkLinkStorage(const std::function<void(bool)>& choose){
    auto menu=std::make_unique<Sidebar>("Store HOME links on"_nx,"Network Direct Play"_nx,Sidebar::Side::RIGHT);
    menu->Add<SidebarEntryCallback>("microSD card"_nx,[choose]{
        if(!nexus::sdnet::Supported()){Message("Install the microSD network Direct Play firmware and restart the Switch."_nx);return;}
        choose(true);
    },"Keep the links and HOME artwork on microSD. Game data streams from your server."_nx);
    menu->Add<SidebarEntryCallback>("USB drive"_nx,[choose]{choose(false);},"Keep your USB drive connected while playing."_nx);
    App::Push(std::move(menu));
}
void ConfirmNetworkGame(SessionPtr session,const Entry& selected,bool sd_links) {
    const auto c=session->connection;
    if(c.protocol=="SMB" && !c.user.empty() && !c.remember_password){
        Message("Turn on Remember password for this SMB location so the game can reconnect after Manager closes."_nx);return;
    }
    std::string prompt=selected.directory?"Link this game folder to HOME? Manager will find its base game, newest update and DLC."_nx:"Link this game file to HOME?"_nx;
    prompt+="\n\n"+std::string(sd_links?"Store the HOME link on microSD. Keep the server online at the same address while playing."_nx:c.protocol=="SD"?"Your game files stay on SD. Keep the USB drive with the HOME links connected while playing."_nx:
        "Keep the USB drive connected and give your server a fixed IP or a reservation in your router."_nx);
    App::Push<OptionBox>(prompt,"Cancel"_nx,"Link to HOME"_nx,0,[=](auto choice){
        if(!choice || *choice!=1)return;
        auto detail=std::make_shared<std::string>();
        App::Push<ProgressBox>(0,"Linking game to HOME"_nx,Leaf(selected.path),[=](ProgressBox* p)->Result{
            CopyIO io(session,p);
            std::vector<Entry> parts;
            R_TRY(NetworkGameParts(io,selected,parts,*detail));
            return LinkRemoteParts(session,io,p,parts,0,*detail,sd_links);
        },[=](Result rc){
            if(R_FAILED(rc))App::PushErrorBox(rc,detail->empty()?"The game could not be linked to HOME."_nx:*detail);
            else Message(*detail);
        },ProgressBoxOption::None,nexus::safety::Operation::MayWrite);
    });
}

void LinkNetworkGame(SessionPtr session,const Entry& selected){
    if(session->protocol=="SMB" || session->protocol=="NFS")
        PickNetworkLinkStorage([=](bool sd){ConfirmNetworkGame(session,selected,sd);});
    else ConfirmNetworkGame(session,selected,false);
}
