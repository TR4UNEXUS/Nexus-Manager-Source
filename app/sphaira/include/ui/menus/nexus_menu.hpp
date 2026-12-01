// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "ui/menus/menu_base.hpp"
#include "ui/scrolling_text.hpp"
#include "nexus/manager.hpp"
#include "nexus/game_order.hpp"
#include "nexus/game_cleanup.hpp"
#include "nexus/mods.hpp"
#include "nexus/mod_contents.hpp"
#include "nexus/release.hpp"
#include "nexus/saltynx.hpp"
#include <map>
#include <set>
#include <atomic>
namespace sphaira::nexusapp::exchange {struct Request;}
namespace sphaira::ui {class Sidebar;}
namespace sphaira::ui::menu::nexusmenu {
struct Menu final : MenuBase {
    explicit Menu(u32 flags=MenuFlag_None);
    ~Menu();
    const char* GetShortTitle() const override {return "Nexus Manager";}
    void Update(Controller*,TouchInfo*) override;
    void Draw(NVGcontext*,Theme*) override;
private:
    enum class Page {Home,More,Installed,Files,Homebrew,Cleanup,Queue,Results,Mods,ModFolders};
    Page page=Page::Home;
    size_t selected{};
    bool usb_source{};
    bool direct_nsp{};
    u64 package_game_id{};
    std::string package_game_name;
    u64 generation{};
    std::string path="/";
    std::vector<nexusapp::Item> files;
    std::vector<nexusapp::Game> game_catalog;
    std::span<nexusapp::Game> games;
    nexus::game_order::Storage game_storage{nexus::game_order::Storage::All};
    nexus::game_order::Sort game_sort{nexus::game_order::Sort::Name};
    void GameViewOptions();
    void ApplyGameView(const std::string& previous_key,size_t previous_index);
    nexus::saltynx::Library salty_library;
    bool HasSaltyDetails() const;
    const char* SaltyLabel(const nexusapp::Game&) const;
    void ShowSaltyDetails();
    std::set<u64> selected_games;
    void ToggleGame();
    void DeleteSelectedGames();
    void ChooseInstallMode(nexus::Target,const std::vector<nexus::batch::Entry>&);
    void AddPackageLinkAction(Sidebar&,const std::vector<nexus::batch::Entry>&);
    bool CanLinkFolder() const;
    void ConfirmPackageLinks(const std::vector<nexus::batch::Entry>&,std::string folder={});
    std::vector<nexusapp::CleanupItem> cleanup_items;
    std::string cleanup_detail;
    nexus::Target cleanup_target{nexus::Target::Sd};
    void ReviewRemoval(const nexusapp::CleanupItem&);
    void DeleteGameOptions(const nexusapp::Game&);
    void ScanCleanupTarget(nexus::Target);
    void ScanTickets();
    void DeleteAllCleanup();
    bool cleanup_tickets{};
    modcontents::Listing mod_listing;
    std::string mod_browse_root;
    void ModActions();
    void ReviewMod(const nexus::mods::Candidate&,bool);
    void DeleteListedMod(const modcontents::Row&);
    void RecoverMods();
    nexus::batch::Selection packages;
    std::shared_ptr<nexus::batch::Report> batch_result;
    std::string batch_source;
    std::map<std::string,int> icons;
    std::set<std::string> icon_checked;
    std::set<u64> title_requested;
    bool refresh_pending{};
    bool actions_dirty{true};
    bool startup_update_started{},startup_update_handled{};
    ScrollingText row_text_scroll{},path_text_scroll{};
    bool title_service_ready{};
    struct IconJob {
        nexusapp::Game game;
        std::vector<u8> bytes;
        Result result{};
        std::atomic_bool done{};
        u64 started{};
        bool warned{};
    };
    std::unique_ptr<IconJob> icon_job;
    Thread icon_thread{};
    bool icon_thread_started{};
    static void ReadIconWorker(void*);
    void PollIcon();
    void QueueIcon(const nexusapp::Game&);
    void Activate();
    void Back();
    void Refresh(bool prefer_games_folder=false);
    void OpenDirectNsp();
    void OpenInstallSources();
    void ChooseSource(bool usb,u64 application_id=0,std::string game_name={},bool direct=false);
    void LeavePackageBrowser();
    void ChooseInstall(const nexusapp::Item&);
    void LaunchHomebrew(const nexusapp::Item&,u64 gen);
    void HomebrewActions(const nexusapp::Item&,u64 gen,bool usb=true);
    void CreateForwarder(const nexusapp::Item&,u64 gen);
    void RunProbe();
    void ChooseBatchDestination();
    void StartBatch(nexus::Target target,const std::vector<nexus::batch::Entry>& entries,bool reuse_existing_usb_only=false);
    void TogglePackage();
    void SelectAllPackages();
    void ReviewBatch();
    void SetupActions();
    void QueueDetails();
    void BatchResultDetails();
    void GameActions(bool primary_move=false);
    void ShowGameActions(const nexusapp::Game&);
    void MoveGameOptions(const nexusapp::Game&,bool move,bool primary=false);
    void BeginTransfer(const nexusapp::Game&,nexus::Target source,nexus::Target target,bool move);
    void MoreOptions();
    void ActivateMore();
    void PortTransferOptions(const nexusapp::Game&,bool move);
    void RefreshBadges();
    void ReviewPcRequests();
    void ReviewPcRequest(const nexusapp::exchange::Request&);
    void TicketManager();
    void TicketPage(std::shared_ptr<nexusapp::TicketLibrary>,size_t);
    void UsbOverview();
    void CleanupTargets();
    void CleanupStorageOptions();
    void Updates();
    void ShowLanguagePicker();
    void CheckForUpdates();
    bool PollStartupUpdate();
    void OpenUsbRepair();
    void ShowUpdatePrompt(const nexus::updates::Release&);
    void RecoverUsbIndexes(u64 only_application=0);
    void ResumeInstalls();
    void ResumeMoves();
    void Report(Result,const std::string&);
    size_t Count() const;
};
}
