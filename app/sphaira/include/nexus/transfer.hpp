// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <switch.h>
#include <string>
#include <memory>
#include <vector>
#include "nexus/ftp_stream.hpp"
#include "nexus/nx_Policy.hpp"
#include "nexus/transfer_policy.hpp"
namespace sphaira::ui {struct ProgressBox;}
namespace sphaira::nexusapp {struct CleanupItem;}
namespace nexus::transfer {
enum class Mode {Off,Cable,Ftp,PairedWifi};
enum class SessionView {Files, Library, Paired};
Result PrepareSession(sphaira::ui::ProgressBox*,SessionView view=SessionView::Files);
Result Start(Mode);
std::string StartupMessage();
struct InstallJob {bool usb{};u64 generation{},size{};std::string path;std::shared_ptr<FtpStream> stream;u64 upload_id{};std::string display_name;std::vector<u8> icon;Target destination{Target::Sd};};
Result RemoveInstalledUpload(const InstallJob&);
bool TakeInstall(InstallJob&);
void FinishInstall(Result);
void PollInstall();
void ShowNextInstall();
bool LibraryStorageAvailable();
Result RunPairedGameRemoval(sphaira::ui::ProgressBox*, const sphaira::nexusapp::CleanupItem&, std::string& status);
Result PairedNetwork(sphaira::ui::ProgressBox*,const std::string&,u64,std::string&);
Result PairedSave(sphaira::ui::ProgressBox*,const std::string&,std::string& detail);
Result PairedCleanup(sphaira::ui::ProgressBox*,const std::string&,bool scan,std::string& detail);
Result PasteFiles(sphaira::ui::ProgressBox*,const std::string& spec,std::string& detail);
Result RemoveBrowserItem(sphaira::ui::ProgressBox*,const std::string& spec,std::string& detail);
Result RemoveListedMod(sphaira::ui::ProgressBox*,const std::string& review,std::string& detail);
Result RegisterUploadedMod(sphaira::ui::ProgressBox*,const std::string& folder,u64 family,u64 generation,std::string& detail);
Result LinkUploadedFolder(sphaira::ui::ProgressBox*,const std::string&,u64 family,u64 generation,std::string& detail);
std::string SharedFolder();
void Stop();
void Poll();
Mode Active();
std::string Status();
}
