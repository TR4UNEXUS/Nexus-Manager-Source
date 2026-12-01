#include "nexus/localize.hpp"
// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/menus/nexus_menu.hpp"
#include "ui/sidebar.hpp"
#include "ui/option_box.hpp"
#include "ui/progress_box.hpp"
#include "app.hpp"
#include "utils/utils.hpp"
namespace sphaira::ui::menu::nexusmenu {
void Menu::DeleteListedMod(const modcontents::Row& row){
    if(row.review.empty())return;
    const auto location=std::string(row.usb?"USB:":"SD:")+row.path;
    auto prompt=std::string("Delete this mod component?\n\n"_nx)+location+"\n"+utils::formatSizeStorage(row.bytes);
    if(row.kind=="USB mod link")prompt+="\nOnly the SD link will be removed. The USB mod files stay on the drive."_nx;
    App::Push<OptionBox>(prompt,"Cancel"_nx,"Delete"_nx,0,[this,row](auto choice){
        if(!choice||*choice!=1)return;auto detail=std::make_shared<std::string>();
        App::Push<ProgressBox>(0,"Deleting mod"_nx,row.path,[row,detail](ProgressBox* p){return modcontents::Remove(p,row,*detail);},
            [this,detail](Result rc){refresh_pending=true;if(R_FAILED(rc))Report(rc,*detail);else App::Notify("Mod removed."_nx);});
    });
}
void Menu::ModActions(){
    if(selected>=mod_listing.rows.size())return;
    const auto r=mod_listing.rows[selected];
    auto options=std::make_unique<Sidebar>(r.kind,std::string(r.usb?"USB:":"SD:")+r.path,Sidebar::Side::RIGHT);
    if(r.directory)options->Add<SidebarEntryCallback>("Browse files"_nx,[this,r]{mod_browse_root=path=r.path;usb_source=r.usb;generation=r.usb?r.generation:0;page=Page::ModFolders;Refresh();},true);
    if(r.usb && (r.kind=="RomFS"||r.kind=="ExeFS")&&!r.review.empty()){
        options->Add<SidebarEntryCallback>("Review USB registration"_nx,[this,r]{
            generation=r.generation;const auto dir=nexus::files::Parent(r.path);
            nexus::mods::Candidate c{r.title,dir,r.title,r.kind=="RomFS",r.kind=="ExeFS"};ReviewMod(c,c.exefs);
        });
    }
    options->Add<SidebarEntryCallback>("Details"_nx,[r]{App::Push<OptionBox>(std::string(r.usb?"USB:":"SD:")+r.path+"\n"+r.kind+" · "+(r.measured?utils::formatSizeStorage(r.bytes):"Size unavailable"_nx),"Back"_nx,[](auto){});});
    if(!r.review.empty())options->Add<SidebarEntryCallback>("Delete mod"_nx,[this,r]{DeleteListedMod(r);},true);
    App::Push(std::move(options));
}
void Menu::ReviewMod(const nexus::mods::Candidate& c,bool exefs){
    const auto gen=generation;auto plan=std::make_shared<nexus::mods::Plan>();auto detail=std::make_shared<std::string>();
    App::Push<ProgressBox>(0,"Review USB mod"_nx,c.name,[c,exefs,gen,plan,detail](ProgressBox* p){return nexus::mods::Review(p,c,exefs,gen,*plan,*detail);},
    [this,c,gen,plan,detail](Result rc){
        if(R_FAILED(rc)){Report(rc,*detail);return;}
        if(plan->changes.empty()){App::Notify("This registration is already up to date. No files changed."_nx);return;}
        uint64_t bytes=0;for(auto& f:plan->changes)bytes+=f.bytes.size();
        const auto text="Register / refresh USB mod?\n\n"_nx+c.name+"\n"+
            std::to_string(plan->file_count)+" RomFS files stay on USB ("_nx+utils::formatSizeStorage(plan->data_bytes)+").\n"+
            std::to_string(plan->changes.size())+" SD cache/journal changes: "_nx+utils::formatSizeStorage(bytes)+".\n\n"+
            (c.ips?"IPS is global build-ID matching, not tied to a title. Only choose trusted GAME patches for your exact version, never system patches. Filenames are preserved.\n\n"_nx:"")+
            "Close games and other installers first. Existing managed files are backed up; unrelated files are not replaced. Missing files are not pruned. Reboot after applying; keep USB connected."_nx;
        App::Push<OptionBox>(text,"Cancel"_nx,"Apply"_nx,0,[this,gen,plan,detail](auto choice){
            if(!choice||*choice!=1)return;
            App::Push<ProgressBox>(0,"Register USB mod"_nx,"Verify, back up and activate"_nx,[plan,detail,gen](ProgressBox* p){return nexus::mods::Install(p,*plan,gen,*detail);},
            [this,detail](Result r){
                if(R_FAILED(r)){Report(r,*detail+"\n\nIf an update was interrupted, choose L: Recover in USB Mods before trying again. USB game data was not removed."_nx);return;}
                App::Push<OptionBox>("USB mod registered.\n\nReboot before starting the game, with USB connected. Changes are discovered when the title starts; active games are not hot-reloaded.\n\nBackups: SD:/switch/usbloader/mod-backups\nOwnership: SD:/switch/usbloader/mod-cache\n\nAdd/change files later, then scan and refresh this title again."_nx,"Back"_nx,"OK",0,[](auto){});refresh_pending=true;
            });
        });
    },ProgressBoxOption::None,nexus::safety::Operation::ReadOnly);
}
void Menu::RecoverMods(){
    App::Push<OptionBox>("Recover an interrupted USB Mods update?\n\nOnly the pending, hash-verified SD changes made by this importer are rolled back. Modified/conflicting files are refused. USB game data and identity markers are kept.\n\nClose games/installers first. Completed registrations are not removed."_nx,"Cancel"_nx,"Recover"_nx,0,[this](auto choice){
        if(!choice||*choice!=1)return;auto detail=std::make_shared<std::string>();
        App::Push<ProgressBox>(0,"Recover USB mod update"_nx,"Restoring verified SD cache files"_nx,[detail](ProgressBox* p){return nexus::mods::Restore(p,*detail);},[this,detail](Result rc){Report(rc,R_SUCCEEDED(rc)?"No pending update remains. USB data is untouched. Reboot if a registration was restored."_nx:*detail);});
    });
}
}
