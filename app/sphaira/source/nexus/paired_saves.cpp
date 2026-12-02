// SPDX-License-Identifier: GPL-3.0-or-later
#include "nexus/manager_tools.hpp"
#include "nexus/transfer.hpp"
#include <algorithm>
#include <array>
#include <cstdio>
#include <mutex>

namespace sphaira::nexusmanager {
namespace {
std::mutex receipt_lock;
std::string receipt_id,receipt_text,contents_key;
SaveContents contents;
constexpr size_t PageSize=128;
std::string BackupKey(const std::string& path) {
    std::array<u8,32> bytes{};
    sha256CalculateHash(bytes.data(),path.data(),path.size());
    return nexusapp::HexId(bytes.data(),bytes.size());
}

}
void ResetSaveReceipt(){std::scoped_lock lock(receipt_lock);receipt_id.clear();receipt_text.clear();contents_key.clear();contents={};}
std::string SaveReceipt(std::string_view id,unsigned page){
    std::scoped_lock lock(receipt_lock);
    if(id.empty() || id!=receipt_id)return {};
    if(contents_key.empty())return page==0?receipt_text:std::string{};
    if(page>=(std::max<size_t>(1,contents.files.size())+PageSize-1)/PageSize)return {};
    std::string text="NXSAVEFILES1\t"+contents_key+"\t"+std::to_string(contents.files.size())+"\t"+
        std::to_string(contents.used)+"\t"+std::to_string(page)+"\n";
    const size_t start=page*PageSize,end=std::min(start+PageSize,contents.files.size());
    for(size_t i=start;i<end;++i){
        const auto& file=contents.files[i];
        text+=std::to_string(file.size)+"\t"+nexusapp::HexId(file.path.data(),file.path.size())+"\n";
    }
    return text;
}
Result RunSaveRequest(ui::ProgressBox* p,const std::string& request,std::string& detail){
    detail="The save could not be read. Close the game and refresh Saves.";
    const auto bar=request.find('|');
    R_UNLESS(bar==32,nexus::Invalid);
    auto nonce=request.substr(0,bar),args=request.substr(bar+1);
    auto sep=args.find('|');auto verb=args.substr(0,sep);
    std::vector<Save> saves;
    R_TRY(ListSaves(p,saves));
    std::string body,inspected_key;
    SaveContents inspected;
    if(verb=="SAVESCAN" && sep==args.npos){
        body="NXSAVES1\n";
        for(const auto& save:saves){
            body+=SaveKey(save)+"\t"+Display(save.name)+"\t"+Display(save.profile)+"\t"+std::to_string(save.info.size)+"\n";
            R_UNLESS(body.size()<=8*1024*1024,nexus::Invalid);
        }
    }else{
        R_UNLESS(sep!=args.npos,nexus::Invalid);
        auto rest=args.substr(sep+1);auto extra=rest.find('|');auto key=rest.substr(0,extra);
        auto row=std::find_if(saves.begin(),saves.end(),[&](const auto& s){return SaveKey(s)==key;});
        R_UNLESS(row!=saves.end(),nexus::Unavailable);
        if(verb=="SAVEFILES" && extra==rest.npos){
            detail="Could not list the files in this save. Close the game and try again.";
            R_TRY(InspectSave(p,*row,inspected));
            inspected_key=key;
        }else if(verb=="SAVEBACK" && extra==rest.npos){
            std::string folder;R_TRY(BackupSave(p,*row,detail,&folder));
            body=folder.substr(folder.find_last_of('/')+1);
        }else{
            std::vector<std::string> folders; R_TRY(ListSaveBackups(p,*row,folders));
            if(verb=="SAVEOPTIONS" && extra==rest.npos){
                body="NXBACKUPS1\n";
                for(const auto& f:folders)body+=BackupKey(f)+"\t"+SaveBackupLabel(f)+"\t"+f.substr(f.find_last_of('/')+1)+"\n";
            }else{
                R_UNLESS(verb=="SAVERESTORE" && extra!=rest.npos,nexus::Invalid);
                const auto chosen=rest.substr(extra+1);
                auto f=std::find_if(folders.begin(),folders.end(),[&](const auto& s){return BackupKey(s)==chosen;});
                R_UNLESS(f!=folders.end(),nexus::Unavailable);
                R_TRY(RestoreSave(p,*row,*f,detail));body=detail;
            }
        }
    }
    std::scoped_lock lock(receipt_lock);receipt_id=nonce;receipt_text=std::move(body);
    contents_key=std::move(inspected_key);contents=std::move(inspected);
    return 0;
}
}
