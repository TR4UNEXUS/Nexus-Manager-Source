#include "nexus/localize.hpp"
// SPDX-License-Identifier: GPL-3.0-or-later
#include "nexus/routing_backup.hpp"
#include "nexus/nx_Client.hpp"
#include "ui/progress_box.hpp"
#include "defines.hpp"
#include <cstdio>
namespace sphaira::nexusapp {
namespace {
Result Supported(){
    nexus::registration::Capabilities c{};R_TRY(serviceDispatch(ncmGetServiceSession(),65033,
        .buffer_attrs={SfBufferAttr_HipcMapAlias|SfBufferAttr_Out},.buffers={{&c,sizeof(c)}}));
    R_UNLESS(nexus::registration::Compatible(c)&&(c.features&4),nexus::registration::FirmwareUpdateRequired);return 0;
}
}
Result QueryConsoleRoutingBackup(nexus::routing_backup::Status&status){
    status={};R_TRY(ncmInitialize());ON_SCOPE_EXIT(ncmExit());R_TRY(Supported());
    R_TRY(serviceDispatch(ncmGetServiceSession(),65034,.buffer_attrs={SfBufferAttr_HipcMapAlias|SfBufferAttr_Out},.buffers={{&status,sizeof(status)}}));
    R_UNLESS(nexus::routing_backup::Valid(status),nexus::Invalid);return 0;
}
Result QueryConsoleRoutingBackupDiagnostic(nexus::routing_backup::Diagnostic&d){
    d={};R_TRY(ncmInitialize());ON_SCOPE_EXIT(ncmExit());
    nexus::registration::Capabilities caps{};
    R_TRY(serviceDispatch(ncmGetServiceSession(),65033,.buffer_attrs={SfBufferAttr_HipcMapAlias|SfBufferAttr_Out},.buffers={{&caps,sizeof(caps)}}));
    R_UNLESS(nexus::registration::Compatible(caps)&&(caps.features&8),nexus::Unavailable);
    R_TRY(serviceDispatch(ncmGetServiceSession(),65037,.buffer_attrs={SfBufferAttr_HipcMapAlias|SfBufferAttr_Out},.buffers={{&d,nexus::routing_backup::DiagnosticSize(caps.features)}}));
    R_UNLESS(nexus::routing_backup::Valid(d),nexus::Invalid);
    nexus::Log("backup-failure-stage",d.result,d.stage);
    nexus::Log("backup-map-index",0,d.index);nexus::Log("backup-expected-bytes",0,d.expected);
    nexus::Log("backup-actual-bytes",0,d.actual);nexus::Log("backup-attempts",0,d.attempts);
    if(nexus::routing_backup::HasMapDetail(d)){
        nexus::Log("backup-map-reason",0,d.reason);
        if(d.row!=UINT32_MAX)nexus::Log("backup-map-row",0,d.row);
        if(d.program_id)nexus::Log("backup-map-title-id",0,d.program_id);
        if(d.reason==4){
            nexus::Log("backup-map-expected-rows",0,d.expected_count);
            nexus::Log("backup-map-actual-rows",0,d.actual_count);
        }
    }
    return 0;
}
std::string ConsoleRoutingBackupReason(Result expected_result){
    // The firmware retains its last failure, which can predate the first
    // successful link. Prefer the live file state for map-related messages.
    if(!expected_result || expected_result==nexus::library::Incomplete ||
       expected_result==nexus::library::NoGames || expected_result==0x003fe805){
        nexus::library::State state{};
        if(R_SUCCEEDED(InspectUsbLibrary(state)) && state!=nexus::library::State::Ready)
            return UsbLibraryAdvice(state);
    }
    nexus::routing_backup::Diagnostic d{};
    if(R_FAILED(QueryConsoleRoutingBackupDiagnostic(d))||!d.result||(expected_result&&expected_result!=d.result))return {};
    if(nexus::routing_backup::HasMapDetail(d)){
        std::string text;
        switch(d.reason){
        case 1:text="The game list could not be read."_nx;break;
        case 2:text="The game-to-content map could not be read."_nx;break;
        case 3:text="The USB file location map could not be read."_nx;break;
        case 4:text="The game list and game-to-content map have different numbers of entries."_nx;
               text+=" ("+std::to_string(d.expected_count)+" / "+std::to_string(d.actual_count)+")";break;
        case 5:text="This game is missing its entry in the game-to-content map."_nx;break;
        case 6:case 9:text="The USB map is missing the link to this game's metadata."_nx;break;
        case 7:case 10:text="The USB map is missing the link to this game's control data."_nx;break;
        case 8:case 11:text="The USB map is missing the link to this game's program data."_nx;break;
        }
        if(d.program_id){
            char id[24];snprintf(id,sizeof(id),"%016llX",static_cast<unsigned long long>(d.program_id));
            text+="\n"+std::string("Title ID"_nx)+" "+id;
        }
        return text+"\n"+std::string("Open Installed games > Repair USB games to review the links, then save the map again."_nx);
    }
    switch(d.stage){
    case 1:case 13:
        return d.result==0x003fe805 ? "A USB repair or import is unfinished. Finish recovery before saving the library backup."_nx :
            "The app could not check for an unfinished USB repair. Keep the SD card connected and try again."_nx;
    case 2:case 14:return "A routing file could not be read. Use Repair USB games to check the current mappings."_nx;
    case 3:case 4:case 15:return "A routing file is incomplete or could not be verified. Existing backups were kept."_nx;
    case 5:return "The console backup save could not be opened or its ownership could not be confirmed. It was not erased."_nx;
    case 6:case 7:return "The saved backup archive needs attention. Any recoverable or rejected copy was kept."_nx;
    case 10:return "The USB library changed while saving. Wait for transfers to finish, then save again."_nx;
    default:return "The console backup could not finish writing or verification. Any previous valid backup was kept."_nx;
    }
}
Result CheckpointConsoleRoutingBackup(){
    R_TRY(ncmInitialize());ON_SCOPE_EXIT(ncmExit());R_TRY(Supported());
    const auto rc=serviceDispatch(ncmGetServiceSession(),65035);nexus::Log("console-routing-backup-N4",rc);return rc;
}
Result ReadConsoleRoutingBackup(ui::ProgressBox*p,nexus::repair::Snapshot&out,nexus::routing_backup::Status&status){
    R_TRY(QueryConsoleRoutingBackup(status));R_UNLESS(status.flags&1,nexus::Invalid);
    R_TRY(ncmInitialize());ON_SCOPE_EXIT(ncmExit());nexus::recovery::Bytes bytes(status.bytes);
    for(u64 offset=0;offset<status.bytes;){
        if(p)R_TRY(p->ShouldExitResult());const auto count=std::min<u64>(0x10000,status.bytes-offset);
        struct {u64 sequence,offset;} input{status.sequence,offset};
        R_TRY(serviceDispatchIn(ncmGetServiceSession(),65036,input,.buffer_attrs={SfBufferAttr_HipcMapAlias|SfBufferAttr_Out},.buffers={{bytes.data()+offset,count}}));offset+=count;
        if(p)p->SetOverallTransfer(1000*offset/status.bytes,10000,"Reading the console's USB library backup"_nx);
    }
    R_UNLESS(nexus::routing_backup::Decode(bytes,status.sequence,out,[](const void*data,size_t size){std::array<u8,32> h{};sha256CalculateHash(h.data(),data,size);return h;}),nexus::Invalid);return 0;
}
static Result ReadLiveRouting(FsFileSystem& sd,nexus::repair::Snapshot& out){
        for(unsigned i=0;i<3;++i){
            char path[FS_MAX_PATH]{};snprintf(path,sizeof(path),"%s",nexus::repair::Live(i).c_str());
            FsFile file{};const auto rc=fsFsOpenFile(&sd,path,FsOpenMode_Read,&file);
            if(rc==MAKERESULT(2,1))continue;R_TRY(rc);ON_SCOPE_EXIT(fsFileClose(&file));
            s64 size{};R_TRY(fsFileGetSize(&file,&size));R_UNLESS(size>=0 && size<=s64(nexus::repair::MaxFile),nexus::Invalid);
            out[i].exists=true;out[i].data.resize(size);if(!size)continue;u64 got{};
            R_TRY(fsFileRead(&file,0,out[i].data.data(),size,FsReadOption_None,&got));R_UNLESS(got==u64(size),nexus::Invalid);
        }return 0;

}
Result ConfirmConsoleRoutingBackup(u64& sequence){
    sequence=0;FsFileSystem sd{};R_TRY(fsOpenSdCardFileSystem(&sd));ON_SCOPE_EXIT(fsFsClose(&sd));
    nexus::repair::Snapshot before,archived,after;
    R_TRY(ReadLiveRouting(sd,before));
    const auto state=nexus::library::Inspect(before);
    const auto gate=nexus::library::BeforeBackup(state);
    if(gate){
        nexus::Log("usb-library-backup-held",gate,static_cast<u64>(state));
        return gate;
    }
    R_TRY(CheckpointConsoleRoutingBackup());
    nexus::routing_backup::Status status{};R_TRY(ReadConsoleRoutingBackup(nullptr,archived,status));
    R_TRY(ReadLiveRouting(sd,after));R_UNLESS(before==after && archived==after,nexus::Invalid);
    sequence=status.sequence;nexus::Log("LR1-console-backup-confirmed",0,sequence);return 0;
}
Result MissingRoutingWithConsoleBackup(bool&available){
    available=false;FsFileSystem sd{};R_TRY(fsOpenSdCardFileSystem(&sd));ON_SCOPE_EXIT(fsFsClose(&sd));
    for(unsigned i=0;i<3;++i){char path[FS_MAX_PATH]{};snprintf(path,sizeof(path),"%s",nexus::repair::Live(i).c_str());FsDirEntryType type{};const auto r=fsFsGetEntryType(&sd,path,&type);
        if(R_SUCCEEDED(r))return 0;if(r!=MAKERESULT(2,1))return r;}
    nexus::routing_backup::Status status{};const auto r=QueryConsoleRoutingBackup(status);
    // Older firmware has no backup command. The existing library scan still
    // supplies its normal diagnosis; never turn this optional probe into failure.
    if(R_SUCCEEDED(r))available=(status.flags&1)!=0;return 0;
}
Result InspectUsbLibrary(nexus::library::State& state){
    using nexus::library::State;
    state=State::Damaged;
    R_TRY(nexus::CheckUsbMutationAllowed());
    FsFileSystem sd{};R_TRY(fsOpenSdCardFileSystem(&sd));ON_SCOPE_EXIT(fsFsClose(&sd));
    nexus::repair::Snapshot files{};
    R_TRY(ReadLiveRouting(sd,files));
    state=nexus::library::Inspect(files);
    if(state==State::New){
        bool remnants=false;
        for(unsigned i=0;i<3;++i){
            char path[FS_MAX_PATH]{};
            snprintf(path,sizeof(path),"%s.bak",nexus::repair::Live(i).c_str());
            FsDirEntryType type{};
            const auto rc=fsFsGetEntryType(&sd,path,&type);
            if(rc==MAKERESULT(2,1))continue;
            R_TRY(rc);remnants=true;break;
        }
        nexus::routing_backup::Status backup{};
        const auto rc=QueryConsoleRoutingBackup(backup);
        if(rc!=nexus::registration::FirmwareUpdateRequired)R_TRY(rc);
        state=nexus::library::Resolve(state,(backup.flags&1)!=0,remnants);
    }
    nexus::Log("usb-library-state",0,static_cast<u64>(state));
    return 0;
}
std::string UsbLibraryAdvice(nexus::library::State state){
    using nexus::library::State;
    switch(state){
    case State::New:return "No USB games have been linked yet. Link a game first. Manager will back up the list automatically."_nx;
    case State::Empty:return "The USB game list is empty. Any previous backup has been kept."_nx;
    case State::Restore:return "The USB game list is missing. Connect the original drive and choose USB library backup > Restore missing USB links."_nx;
    case State::Partial:return "Some USB game list files are missing. Open Repair USB games to review the links. Your backup was kept."_nx;
    case State::Damaged:return "The USB game list cannot be read. Keep the existing files and check the microSD card before trying again."_nx;
    case State::MissingLinks:return "Some USB game links are incomplete. Use Repair USB games to check them. Your backup was kept."_nx;
    default:return {};
    }
}
}
