#include "nexus/shared_library_format.hpp"
#include "nexus/automatic_library.hpp"
#include "nexus/usb_import.hpp"
#include "nexus/pc_direct_play.hpp"
#include "nexus/manager.hpp"
#include "nexus/hats.hpp"
#include "nexus/nx_Client.hpp"
#include "nexus/usb_library_startup.hpp"
#include "ui/progress_box.hpp"
#include "ui/option_box.hpp"
#include "app.hpp"
#include <sstream>

namespace sphaira::nexusapp {
namespace {
struct Index {
    u64 generation{};
    size_t damaged{};
    nexus::sharedlibrary::Games games;
    std::string file,report;
};
bool Absent(Result rc){return rc==MAKERESULT(140,205)||rc==MAKERESULT(2,1);}
Result ReadIndex(Index& index){
    nexus::Client usb;nexus::Status status{};R_TRY(usb.Query(status));
    R_UNLESS(status.Available(),nexus::Unavailable);
    index.generation=status.generation;
    std::vector<nexus::Entry> entries;
    auto rc=usb.List(status.generation,"/NexusLibrary",entries);
    if(!Absent(rc))R_TRY(rc);
    for(const auto& entry:entries){
        std::string name=entry.name;
        if(!entry.directory&&nexus::sharedlibrary::Revision(name)&&name>index.file)index.file=name;
    }
    auto path=index.file.empty()?std::string("/Nexus-library.nxi"):"/NexusLibrary/"+index.file;
    nexus::Info info{};
    index.report="The USB library catalogue could not be read."_nx;
    const auto manual=usb.Stat(status.generation,path,info);
    if(index.file.empty() && Absent(manual)){
        R_TRY(ReadAutomaticLibrary(status.generation,index.games,index.damaged));
        index.report="No USB library index was found. Open Manager from HOME on the original Switch with this drive connected, then try again."_nx;
        if(index.games.empty() && index.damaged){
            index.report="The USB library index is damaged. Open Manager on the original Switch or import from a PC library export."_nx;
            return nexus::Invalid;
        }
        R_UNLESS(!index.games.empty(),manual);
        index.file="/NexusLibrary/automatic";
        return usb.Check(status.generation);
    }
    R_TRY(manual);
    index.report="The library index is incomplete or unreadable. Export it again from the first Switch."_nx;
    R_UNLESS(!info.directory&&info.size>0&&info.size<=nexus::sharedlibrary::MaxIndex,nexus::Invalid);
    std::string bytes(info.size,'\0');u64 got{};
    R_TRY(usb.Read(status.generation,path,0,bytes.data(),bytes.size(),got));
    R_UNLESS(got==info.size&&nexus::sharedlibrary::Parse(bytes,index.games),nexus::Invalid);
    if(!index.file.empty()){
        u8 digest[32];sha256CalculateHash(digest,bytes.data(),bytes.size());
        char prefix[9];snprintf(prefix,sizeof(prefix),"%02x%02x%02x%02x",digest[0],digest[1],digest[2],digest[3]);
        R_UNLESS(index.file.substr(16,8)==prefix,nexus::Invalid);
    }
    R_TRY(ReadAutomaticLibrary(status.generation,index.games,index.damaged));
    index.file=path;return usb.Check(status.generation);
}
Result ImportIndex(ui::ProgressBox* p,Index& index){
    R_TRY(ncmInitialize());
    ON_SCOPE_EXIT(ncmExit());
    R_TRY(nexus::CheckUsbFirmware());
    nexus::Client usb;R_TRY(usb.Check(index.generation));
    UsbImportScan scan;
    const auto scan_result=ScanUsbImports(p,scan,index.generation);
    if(R_FAILED(scan_result)){index.report=scan.detail;return scan_result;}
    R_UNLESS(scan.complete,nexus::Invalid);
    std::set<u64> present;
    std::erase_if(scan.titles,[&](const auto& row){
        auto g=index.games.find(row.record.application_id);
        if(g==index.games.end()||!g->second.usb)return true;
        present.insert(g->first);return false;
    });
    UsbImportResult result;
    if(!scan.titles.empty()){
        const auto rc=ImportUsbLibrary(p,scan,result,true);
        if(R_FAILED(rc)){index.report=result.detail+"\n"+result.report_path;return rc;}
    }
    std::vector<PcDirectPlay> receipts,previous;
    R_TRY(ListPcDirectPlay(index.generation,receipts));
    R_TRY(ListPcDirectPlay(index.generation,previous,nullptr,true));
    receipts.insert(receipts.end(),previous.begin(),previous.end());
    size_t linked{},missing{},internal{};std::string issues;
    auto issue=[&](const std::string& name,const std::string& why){
        if(issues.size()<1100)issues+="\n"+name+" — "+why;
    };
    for(auto& [family,g]:index.games){
        if(!g.usb){++internal;continue;}
        R_TRY(p->ShouldExitResult());R_TRY(usb.Check(index.generation));
        std::string detail;Result rc{};
        if(!g.paths.empty()){
            std::vector<std::string> paths(g.paths.begin(),g.paths.end());
            rc=LinkUsbPackages(p,index.generation,paths,detail,family,true);
        }else{
            auto req=std::find_if(receipts.begin(),receipts.end(),[&](const auto& item){return item.family==family;});
            if(req==receipts.end()){
                if(!present.contains(family)){++missing;issue(g.name,"Game files could not be located on this drive."_nx);}
                continue;
            }
            rc=ImportPcDirectPlay(p,*req,detail);
        }
        if(R_SUCCEEDED(rc)){++linked;continue;}
        ++missing;issue(g.name,detail.empty()?"Could not link this game. Check its files and permissions."_nx:detail);
        R_TRY(p->ShouldExitResult());R_TRY(usb.Check(index.generation));
    }
    for(const auto& row:scan.titles)
        if(row.status==UsbImportStatus::TicketMissing||row.status==UsbImportStatus::Incomplete)
            issue(row.name,UsbImportStatusText(row.status));
    std::ostringstream report;
    report<<"USB content records added: "<<result.imported<<"\nDirect Play games linked: "<<linked
          <<"\nRecords skipped or already present: "<<result.skipped<<"\nGames without a usable USB link: "<<missing
          <<"\nSD, internal or unlocated games listed only: "<<internal<<issues;
    if(!result.report_path.empty())report<<"\n\n"<<result.report_path;
    if(result.restart)report<<"\nRestart your Switch before playing the imported games.";
    index.report=report.str();
    return usb.Check(index.generation);
}
}
void DisplaySharedUsbLibrary(){
    StopUsbLibraryStartupCheck();
    if(App::IsApplet()||!nexus::hats::SupportsPcLibrary()){
        App::Push<ui::OptionBox>("Open Nexus Manager from HOME on a Switch running Nexus HATS to import a shared library."_nx,"Back"_nx,[](auto){});
        return;
    }
    auto index=std::make_shared<Index>();
    App::Push<ui::ProgressBox>(0,"Shared USB library"_nx,"Reading the index"_nx,[index](ui::ProgressBox*)->Result{
            R_TRY(ncmInitialize());ON_SCOPE_EXIT(ncmExit());R_TRY(nexus::CheckUsbFirmware());
            return ReadIndex(*index);
        },
        [index](Result rc){
            if(R_FAILED(rc)){App::PushErrorBox(rc,index->report);return;}
            size_t usb=0;for(const auto& [id,g]:index->games)if(g.usb)++usb;
            if(!usb){App::Push<ui::OptionBox>("This index contains no games identified on USB."_nx,"Close"_nx,[](auto){});return;}
            std::string prompt="USB games in this index: "_nx+std::to_string(usb)+"\n"+index->file+
                "\n\nAdd the games available on this drive to HOME? Games that need a ticket for this Switch will be listed."_nx;
            if(index->damaged)prompt+="\nUnreadable backup entries skipped: "_nx+std::to_string(index->damaged);
            App::Push<ui::OptionBox>(prompt,"Cancel"_nx,"Add to HOME"_nx,0,[index](auto choice){
                if(!choice||*choice!=1)return;
                index->report.clear();
                App::Push<ui::ProgressBox>(0,"Shared USB library"_nx,"Adding games to HOME"_nx,
                    [index](ui::ProgressBox* p){return ImportIndex(p,*index);},[index](Result result){
                        if(R_FAILED(result))App::PushErrorBox(result,index->report.empty()?"Shared library import stopped. Check the USB connection and retry."_nx:index->report);
                        else App::Push<ui::OptionBox>(index->report,"Close"_nx,[](auto){});
                    });
            });
        },ui::ProgressBoxOption::None,nexus::safety::Operation::ReadOnly);
}
}

