// Included by home_badges.cpp. Use the base program registered on this console;
// adding DLC or reviewing an already installed package must not change its badge.
Result RouteBadge(std::string_view key,bool sd,int& state) {
    R_UNLESS(netplay::Key(key),Invalid);
    const auto file=std::string(netplay::Directory)+"/"+std::string(key)+".link";
    auto* f=std::fopen(file.c_str(),"rb");
    R_UNLESS(f,nexus::Unavailable);
    netplay::Route route{};
    const bool read=std::fread(&route,1,sizeof(route),f)==sizeof(route) &&
                    std::fgetc(f)==EOF && !std::ferror(f);
    std::fclose(f);
    R_UNLESS(read && netplay::Sane(route),Invalid);
    u8 hash[32];sha256CalculateHash(hash,&route,sizeof(route));
    R_UNLESS(netplay::Hex(hash)==key,Invalid);
    using nexus_badge::Style;
    if(netplay::OnSd(route)){
        R_UNLESS(!sd,Invalid);
        state=static_cast<int>(Style::SdSourceUsb);
    }else if(route.nfs){
        state=static_cast<int>(sd?Style::NfsSd:Style::NfsUsb);
    }else{
        state=static_cast<int>(sd?Style::SmbSd:Style::SmbUsb);
    }
    return 0;
}

Result ResolveHomeBadge(u64 app,int& state) {
    nexus::Client usb;nexus::Status status{};
    // On older packs keep their existing USB badge behaviour.
    R_TRY(usb.Query(status));
    if(!(status.reserved&nexus_badge::SourceCapability))return 0;
    std::vector<ncm::ContentStorageRecord> records;
    R_TRY(ns::GetApplicationRecords(app,records));
    bool found_base=false,found_native=false;
    for(const auto& r:records){
        if(r.key.type!=NcmContentMetaType_Application || r.key.id!=app)continue;
        found_base=true;
        if(r.storage_id==NcmStorageId_BuiltInUser){found_native=true;continue;}
        if(r.storage_id!=NcmStorageId_SdCard)continue;
        NcmContentMetaDatabase db{};
        R_TRY(ncmOpenContentMetaDatabase(&db,NcmStorageId_SdCard));
        ON_SCOPE_EXIT(ncmContentMetaDatabaseClose(&db));
        NcmContentId program{};
        R_TRY(ncmContentMetaDatabaseGetContentIdByTypeAndIdOffset(&db,&program,&r.key,NcmContentType_Program,0));
        NcmContentStorage cs{};
        R_TRY(OpenStorage(nexus::Target::Sd,cs));
        ON_SCOPE_EXIT(ncmContentStorageClose(&cs));
        bool has{};R_TRY(ncmContentStorageHas(&cs,&has,&program));
        if(has){
            s64 bytes{};R_TRY(ncmContentStorageGetSizeFromContentId(&cs,&bytes,&program));
            if(bytes==nexus_sdnet::FileBytes){
                nexus_sdnet::Member m{};
                R_TRY(ncmContentStorageReadContentIdFile(&cs,&m,sizeof(m),&program,nexus_sdnet::HeaderBytes));
                if(nexus_sdnet::Valid(m,&program))return RouteBadge(netplay::Hex(m.route),true,state);
            }
            found_native=true;
        }
        if(status.Available()){
            std::string package;
            auto rc=usb.RegisteredPackagePath(status.generation,CanonicalUsbContentPath(program),package);
            if(rc==MAKERESULT(140,205) || rc==MAKERESULT(2,1))continue;
            R_TRY(rc);
            constexpr std::string_view prefix=netplay::Prefix;
            if(package.starts_with(prefix)){
                const std::string_view alias=package;
                R_UNLESS(alias.size()==prefix.size()+64+4 && (alias.ends_with(".nsp") || alias.ends_with(".xci")),Invalid);
                return RouteBadge(alias.substr(prefix.size(),64),false,state);
            }
            state=package.empty()?(state==2?2:1):static_cast<int>(nexus_badge::Style::DirectUsb);
            return 0;
        }
    }
    state=(!found_base || found_native || status.Available())?0:-1;
    return 0;
}
