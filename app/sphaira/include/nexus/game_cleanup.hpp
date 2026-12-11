// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <atomic>
#include <set>
#include "nexus/manager.hpp"
#include <memory>
namespace sphaira::nexusapp {
enum class CleanupKind { Game, Content, Placeholder, Ticket };
struct CleanupItem {
    CleanupKind kind{};
    Target target{};
    u64 application{},generation{},bytes{};
    NcmContentId content{};
    std::string name,reason;
    // Cleanup eligibility must be rechecked independently of an explicit uninstall.
    bool cleanup_only{};
    bool include_game_packages{};
};
struct CleanupScan {
    std::vector<CleanupItem> items;
    std::string detail;
};
struct RemovalState;
struct TicketRemovalState;
struct ReviewedPackage {
    std::string path;
    u64 size{};
    std::array<u8,32> directory_hash{};
    bool operator==(const ReviewedPackage&)const=default;
};
Result InspectRemovalPackage(u64 generation,const std::string& path,ReviewedPackage&,std::set<std::array<u8,16>>& ids);
struct GameRemovalPlan {
    std::vector<ReviewedPackage> packages;
    std::shared_ptr<const RemovalState> state;
    std::shared_ptr<const TicketRemovalState> ticket_state;
    CleanupItem item;
    size_t files{},shared{},records{},retained{};
    u64 bytes{};
    std::string detail;
};
struct GameRemovalReport {
    size_t removed{},tickets_removed{},tickets_used{};
    bool tickets_pending{};
    std::string ticket_detail;
    u64 bytes{};
    bool started{},restart{},complete{};
    std::string detail;
};
struct CleanupBatchEntry {
    CleanupItem item;
    std::array<u8,32> selection{};
    size_t files{};u64 bytes{};
    bool ready{};Result result{};
    std::string detail;
};
struct CleanupBatchPlan {
    std::vector<CleanupBatchEntry> entries;
    size_t ready{},skipped{},files{};u64 bytes{};
    bool complete{},tickets{};
};
struct CleanupBatchReport {
    size_t removed{},skipped{},failed{},files{},retained{},tickets_removed{},tickets_used{},tickets_pending{};u64 bytes{};
    bool restart{},complete{};
    std::vector<u64> removed_games;
    std::string detail;
};
Result PreviewCleanupBatch(ui::ProgressBox*,const std::vector<CleanupItem>&,CleanupBatchPlan&);
Result ApplyCleanupBatch(ui::ProgressBox*,const CleanupBatchPlan&,CleanupBatchReport&);
enum class TicketUse { InUse, Unused, Registered, Uncertain };
struct LibraryTicket { CleanupItem item; TicketUse use; };
struct TicketLibrary { std::vector<LibraryTicket> tickets; std::string detail; };
// Inventory and preview never change games. Only ApplyGameRemoval deletes the
// exact reviewed physical files after a new inventory has matched the preview.
Result ScanUnlinkedContent(ui::ProgressBox*,Target,CleanupScan&);
Result ScanCleanup(ui::ProgressBox*,Target,CleanupScan&);
Result ScanTicketLibrary(ui::ProgressBox*,TicketLibrary&);
Result ScanUnusedTickets(ui::ProgressBox*,CleanupScan&);
Result ScanGameLocations(ui::ProgressBox*,std::vector<Game>&);
Result PreviewGameRemoval(ui::ProgressBox*,const CleanupItem&,GameRemovalPlan&);
Result ApplyGameRemoval(ui::ProgressBox*,const GameRemovalPlan&,GameRemovalReport&);
struct PcRemoval {std::string filename;u64 generation{},game{};std::array<u8,32> digest{};};
Result ListPcRemovals(ui::ProgressBox*,std::vector<PcRemoval>&,const std::atomic_bool* cancel=nullptr,std::set<std::array<u8,16>>* verified_absences=nullptr);
Result FinishPcRemoval(ui::ProgressBox*,const PcRemoval&,bool& changed);
}
