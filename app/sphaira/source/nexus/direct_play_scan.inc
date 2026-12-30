// SPDX-License-Identifier: GPL-3.0-or-later
// The same discovery and review flow serves local drives and network shares.
using DirectLibrary=nexus::direct_play::Library;
std::string DirectGameName(u64 id,const std::string& path){
    NcmContentMetaKey app{};app.id=id;app.type=NcmContentMetaType_Application;
    auto name=nexus::titles::GameName(app,id);
    if(!name.empty())return name;
    name=Leaf(path);const auto ext=name.rfind('.');
    if(ext!=name.npos)name.resize(ext);
    const auto tags=name.find(" [");if(tags!=name.npos)name.resize(tags);
    if(name.empty() || name.front()=='[' || nexus::linked_folder::PartsDirectory(name)){
        auto parent=Parent(path);
        while(parent!="/" && nexus::linked_folder::PartsDirectory(Leaf(parent)))parent=Parent(parent);
        name=Leaf(parent);
    }
    if(!name.empty())return nexus::librarytext::Display(name);
    char text[17];std::snprintf(text,sizeof(text),"%016llX",static_cast<unsigned long long>(id));return text;
}
std::string PartSummary(const nexus::direct_play::Game& game){
    bool base=false,update=false;size_t dlc=0;
    for(const auto& [key,revision]:game.versions){
        if(key.first==0x80)base=true;
        if(key.first==0x81)update=true;
        if(key.first==0x82)++dlc;
    }
    std::string text=base?"Base game"_nx:"Needs an existing base game"_nx;
    if(update)text+=" + "+std::string("update"_nx);
    if(dlc)text+=" + "+std::to_string(dlc)+" DLC";
    return text;
}
void ConfirmScannedGames(SessionPtr session,std::shared_ptr<DirectLibrary> library,std::vector<u64> apps,bool sd_links){
    if(apps.empty())return;
    std::string prompt=apps.size()==1?library->games.at(apps.front()).name+"\n"+PartSummary(library->games.at(apps.front())):
        std::to_string(apps.size())+" games"_nx;
    prompt+="\n\n"+std::string(sd_links?"Link to HOME using microSD? Keep the server online at the same address while playing."_nx:"Link to HOME with the newest matching update and DLC? Keep the USB drive connected while playing."_nx);
    size_t conversions=0;
    for(const auto app:apps)for(const auto& file:library->games.at(app).CurrentPackages())
        if(nexus::direct_play::NeedsConversion(file.path))++conversions;
    if(conversions){
        prompt+="\n\n"+std::to_string(conversions)+" compressed file(s). "_nx;
        prompt+=session->protocol=="USB"?
            "Create playable NSP or XCI copies on USB and link them? Originals are kept."_nx:
            "Save playable NSP or XCI copies beside the originals on the NAS and link them? This needs write access and free space. Originals are kept."_nx;
    }
    if(session->protocol=="SMB" && !session->connection.user.empty() && !session->connection.remember_password){
        Message("Save the SMB password before linking so the game can connect after Manager closes."_nx);return;
    }
    App::Push<OptionBox>(prompt,"Cancel"_nx,conversions?"Convert and link"_nx:"Link to HOME"_nx,0,[=](auto choice){
        if(!choice || *choice!=1)return;
        struct Report {size_t linked{};std::vector<std::string> failures;};
        auto report=std::make_shared<Report>();
        App::Push<ProgressBox>(0,"Linking games to HOME"_nx,"Direct Play"_nx,[=](ProgressBox* p)->Result{
            CopyIO io(session,p,session->usb_generation);
            for(const auto id:apps){
                R_TRY(p->ShouldExitResult());
                const auto& game=library->games.at(id);auto parts=game.CurrentPackages();std::string detail;
                p->NewTransfer(game.name);
                Result rc=nexus::Unavailable;
                if(session->protocol=="USB"){
                    std::vector<std::string> paths;
                    for(const auto& f:parts)paths.push_back(f.path);
                    rc=nexusapp::LinkUsbPackages(p,session->usb_generation,paths,detail,id,true);
                }
#ifdef NEXUS_NETWORK_DIRECT_PLAY
                else {
                    detail="Could not prepare the network files. Check the share and scan again."_nx;
                    rc=nexus::direct_play::PrepareRemote(parts,conversions!=0,
                        [&]{return io.Check();},
                        [&](const auto& path,auto& entry,bool& exists){return io.Stat(false,path,entry,exists);},
                        [&](const Entry& file){
                            io.EndRead();p->NewTransfer(Leaf(file.path));
                            return ConvertOnNas(session,p,file,detail);
                        },nexus::Invalid,CopyIO::Conflict);
                    if(rc==CopyIO::Conflict)detail="A file with the destination name already exists. Scan again to use the existing copy."_nx;
                    if(R_SUCCEEDED(rc))rc=LinkRemoteParts(session,io,p,parts,id,detail,sd_links);
                }
#endif
                if(R_SUCCEEDED(rc))++report->linked;
                else {
                    char code[16];std::snprintf(code,sizeof(code),"0x%08X",rc);
                    report->failures.push_back(game.name+"\n"+detail+" ("+code+")");
                    R_TRY(p->ShouldExitResult());
                }
            }
            return 0;
        },[=](Result rc){
            std::string result=std::to_string(report->linked)+" / "+std::to_string(apps.size())+" games linked or already on HOME."_nx;
            if(R_FAILED(rc))result+="\n"+std::string("Linking stopped."_nx);
            if(report->failures.empty()){Message(result);return;}
            auto issues=std::make_unique<Sidebar>("Direct Play results"_nx,result,Sidebar::Side::RIGHT,1280.f);
            for(const auto& why:report->failures)issues->Add<SidebarEntryCallback>(why.substr(0,why.find('\n')),[why]{Message(why);});
            App::Push(std::move(issues));
        },ProgressBoxOption::None,nexus::safety::Operation::MayWrite);
    });
}
void LinkScannedGames(SessionPtr session,std::shared_ptr<DirectLibrary> library,std::vector<u64> apps){
#ifdef NEXUS_NETWORK_DIRECT_PLAY
    if(session->protocol=="SMB" || session->protocol=="NFS"){
        PickNetworkLinkStorage([=](bool sd){ConfirmScannedGames(session,library,apps,sd);});return;
    }
#endif
    ConfirmScannedGames(session,library,apps,false);
}
void ReviewDirectScan(SessionPtr session,std::shared_ptr<DirectLibrary> library,const std::string& path){
    if(library->games.empty() && library->skipped.empty()){
        Message(std::string("No game packages found in this folder or its subfolders."_nx)+"\n"+path);return;
    }
    auto results=std::make_shared<BrowserModel>();std::vector<BrowserRow> rows;std::vector<u64> order;
    for(const auto& [id,g]:library->games)order.push_back(id);
    std::sort(order.begin(),order.end(),[&](u64 a,u64 b){return library->games.at(a).name<library->games.at(b).name;});
    if(order.size()>1){
        rows.push_back({"Link all games to HOME"_nx,std::to_string(order.size())+" games"_nx,BrowserKind::Action,
            [session,library,order]{LinkScannedGames(session,library,order);}});
    }
    for(const auto id:order){
        const auto& game=library->games.at(id);
        rows.push_back({game.name,PartSummary(game),BrowserKind::File,[session,library,id]{LinkScannedGames(session,library,{id});}});
    }
    if(!library->skipped.empty()){
        rows.push_back({"Files skipped"_nx,std::to_string(library->skipped.size()),BrowserKind::Action,[library]{
            auto details=std::make_shared<BrowserModel>();std::vector<BrowserRow> files;
            for(const auto& reason:library->skipped){
                auto end=reason.find('\n');auto file=reason.substr(0,end);
                files.push_back({Leaf(file),"Details"_nx,BrowserKind::File,[reason]{Message(reason);}});
            }
            details->Replace("Files skipped"_nx,"Direct Play"_nx,std::move(files),"Choose a file to see why it was skipped."_nx,{});
            App::Push<ui::menu::network::Browser>(details);
        }});
    }
    auto heading=std::to_string(order.size())+" games found"_nx;
    if(!library->skipped.empty())heading+="  /  "+std::to_string(library->skipped.size())+" files skipped"_nx;
    results->Replace(std::move(heading),path,std::move(rows),"Choose a game to link its base, newest update and DLC to HOME."_nx,{});
    App::Push<ui::menu::network::Browser>(results);
}
Result ReadDirectFolder(SessionPtr session,const std::string& root,ProgressBox* p,DirectLibrary& library,std::string& detail,bool offer_conversion=false){
    const bool usb=session->protocol=="USB",sd=session->protocol=="SD";
    CopyIO io(session,p,session->usb_generation);
    std::vector<Entry> packages;
    detail="Could not finish reading this folder. Check the connection, or choose a smaller folder."_nx;
    R_TRY(nexus::direct_play::Find(root,usb||sd,sd,packages,[&](const std::string& path,std::vector<Entry>& entries)->Result{
        p->SetProgressNote(path);
        std::vector<std::string> names;R_TRY(io.List(usb,path,names));
        for(const auto& name:names){
            if(nexus::direct_play::SkipDirectory(name,usb||sd,sd))continue;
            auto child=Child(path,name);
            if(!Canonical(child)){library.skipped.push_back(child+"\n"+std::string("Unsupported path."_nx));continue;}
            Entry e;bool exists=false;const auto stat=io.Stat(usb,child,e,exists);
            if(stat==nexus::Invalid)continue;
            R_TRY(stat);
            if(exists)entries.push_back(std::move(e));
        }
        return 0;
    },[&]{return io.Check();},nexus::Invalid));
    if(packages.empty())return 0;
    detail="Could not open the service used to read game information."_nx;
    R_TRY(splCryptoInitialize());ON_SCOPE_EXIT(splCryptoExit());
    auto keys=std::make_unique<sphaira::keys::Keys>();R_TRY(sphaira::keys::parse_keys(*keys,false));
    detail="The scan could not finish reading the selected source."_nx;
    std::set<std::string> originals;
    for(const auto& e:packages)originals.insert(usb||sd?Fold(e.path):e.path);
    size_t index=0;
    for(const auto& file:packages){
        R_TRY(io.Check());
        ++index;p->SetDetailedProgress(nexus::WorkPart(index-1,packages.size(),100),"Reading game information"_nx,Leaf(file.path),std::to_string(index)+" / "+std::to_string(packages.size()));
        std::string reason;
        if(nexus::package::SplitPart(file.path))reason="Use a complete game package for Direct Play."_nx;
        const auto playable=nexus::linked_folder::LinkPath(file.path);
        if(!usb && playable!=file.path){
            if(originals.contains(sd?Fold(playable):playable))continue;
            if(sd || !offer_conversion || (session->protocol!="SMB" && session->protocol!="NFS"))
                reason=sd?"Prepare the NSP or XCI before linking from microSD."_nx:"Select this NSZ or XCZ in the browser and choose Convert on NAS. Then scan again."_nx;
        }
        if(reason.empty()){
            DirectScanSource source(io,file,usb);std::vector<nexus::direct_play::Record> records;
            const auto rc=yati::InspectDirectPlayPackage(source,file.path,file.size,*keys,records,reason);
            io.EndRead();
            if(R_SUCCEEDED(rc)){
                if(library.Add(file,records,DirectGameName(records.front().app,file.path)))continue;
                reason="This package contains more than one game's metadata. Choose separate game packages."_nx;
            }else {
                nexus::Log("direct-play-scan-package",rc,index);
                if(reason.empty())reason="Could not read this game's content information."_nx;
                char code[20];std::snprintf(code,sizeof(code)," (0x%08X)",rc);reason+=code;
            }
        }
        library.skipped.push_back(file.path+"\n"+reason);
    }
    p->SetDetailedProgress(100,"Scan complete"_nx,{},{});return io.Check();
}
void ScanDirectFolder(SessionPtr session,const std::string& root){
    auto library=std::make_shared<DirectLibrary>();auto detail=std::make_shared<std::string>();
    App::Push<ProgressBox>(0,"Scanning for games"_nx,root,[=](ProgressBox* p)->Result{
        return ReadDirectFolder(session,root,p,*library,*detail,true);
    },[=](Result rc){
        if(rc==Result_TransferCancelled)return;
        if(R_FAILED(rc))App::PushErrorBox(rc,*detail);
        else ReviewDirectScan(session,library,root);
    },ProgressBoxOption::None,nexus::safety::Operation::ReadOnly);
}
