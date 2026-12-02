// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "nexus/manager.hpp"
namespace sphaira::nexusmanager {
struct Save { FsSaveDataInfo info{}; std::string name,profile; std::shared_ptr<std::vector<u8>> icon; };
Result ListSaves(ui::ProgressBox*,std::vector<Save>&,bool artwork=false);
struct SaveFile { std::string path; u64 size; };
struct SaveContents { std::vector<SaveFile> files; u64 used{}; };
Result InspectSave(ui::ProgressBox*,const Save&,SaveContents&);
std::string SaveKey(const Save&);
void ResetSaveReceipt();
std::string SaveReceipt(std::string_view,unsigned page=0);
Result RunSaveRequest(ui::ProgressBox*,const std::string&,std::string&);
Result BackupSave(ui::ProgressBox*,const Save&,std::string& detail,std::string* completed_path=nullptr);
Result ListSaveBackups(ui::ProgressBox*,const Save&,std::vector<std::string>&);
Result RestoreSave(ui::ProgressBox*,const Save&,const std::string& folder,std::string& detail);
Result InspectFile(ui::ProgressBox*,bool usb,u64 generation,const nexusapp::Item&,bool hash,std::string&);
std::string SaveBackupLabel(const std::string& folder);
std::string SaveDetails(const Save&);
std::string Display(std::string text);
}
