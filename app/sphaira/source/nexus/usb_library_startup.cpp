// SPDX-License-Identifier: GPL-3.0-or-later
#include "nexus/usb_library_startup.hpp"
#include "nexus/library_exchange.hpp"
#include "nexus/usb_import.hpp"
#include "nexus/usb_ticket_prepare.hpp"
#include "nexus/pc_direct_play.hpp"
#include "nexus/game_cleanup.hpp"
#include "nexus/hats.hpp"
#include "nexus/lifecycle.hpp"
#include "nexus/nx_Client.hpp"
#include "nexus/routing_backup.hpp"
#include "utils/thread.hpp"
#include "app.hpp"
#include <algorithm>
#include <atomic>
#include <set>

namespace sphaira::nexusapp {
namespace {
struct Detection {
    Thread thread{};
    std::atomic_bool cancel{}, done{};
    bool attempted{}, started{};
    bool checked_removals{}, checked_direct{};
    std::shared_ptr<std::vector<PcDirectPlay>> direct;
    std::shared_ptr<std::vector<PcRemoval>> removals;
    std::shared_ptr<UsbImportScan> ready;
} detection;

bool Stopped() { return detection.cancel.load() || !nexus::lifecycle::CanPoll(); }

void SelectNewFamilies(UsbImportScan& scan) {
    const auto plan = PlanUsbLibrary(scan);
    std::set<u64> additions;
    for (size_t i=0; i<scan.titles.size(); ++i) {
        const auto& row = scan.titles[i];
        if (plan.selected[i] && row.needs_home_import) additions.insert(row.record.application_id);
    }
    // Keep every sibling (including native versions and blockers) for the normal
    // transaction planner. Never automatically repair an unrelated ready item.
    std::erase_if(scan.titles, [&](const auto& row) {
        const auto family = row.record.application_id;
        return !additions.contains(family);
    });
}

void DetectPcInstalls(void*) {
    auto detect = []() -> std::shared_ptr<UsbImportScan> {
        if (Stopped() || !nexus::hats::SupportsPcLibrary()) return {};
        nexus::Client usb;
        nexus::Status status{};
        // A bus-powered drive can still be mounting when Manager opens.
        for (int attempt=0; attempt<50; ++attempt) {
            if (Stopped() || R_FAILED(usb.Query(status))) return {};
            if (status.Available()) break;
            svcSleepThread(200'000'000);
        }
        if (!status.Available() || Stopped()) return {};
        // PC Manager 0.1.x keeps this empty session file even for packages with
        // multiple titles, no ticket or no display-name hint. A newly discovered
        // drive can receive backup files. HOME registration runs in the foreground.
        nexus::Info session{};
        const auto session_rc=usb.Stat(status.generation,"/nexus/pc-import/v1/session.lock",session);
        const bool pc_drive=R_SUCCEEDED(session_rc)&&!session.directory&&!session.size;
        if(!pc_drive&&session_rc!=MAKERESULT(140,205)&&session_rc!=MAKERESULT(2,1))return {};
        if(Stopped())return {};
        nexus::Info partial{};
        auto absent=[&](const char* path){
            auto rc=usb.Stat(status.generation,path,partial);
            return rc==MAKERESULT(140,205) || rc==MAKERESULT(2,1);
        };
        if (!absent("/nexus/pc-import/v1/content.partial")) return {};
        for(const auto* name:{"/nexus/pc-import/v1/install-stage","/nexus/pc-import/v1/install-ready","/nexus/pc-import/v1/replace-stage","/nexus/pc-import/v1/replace-ready"})
            if(!absent(name))return {};
        bool pending{}, needs_backup{};
        if (R_FAILED(UsbImportPending(pending)) || pending || Stopped()) return {};
        if (R_FAILED(MissingRoutingWithConsoleBackup(needs_backup)) || needs_backup || Stopped()) return {};
        if(pc_drive&&!detection.checked_removals){
            auto removed=std::make_shared<std::vector<PcRemoval>>();
            const auto rc=ListPcRemovals(nullptr,*removed,&detection.cancel);
            if(R_FAILED(rc)){nexus::Log("pc-startup-removals",rc);return {};}
            if(!removed->empty()){detection.removals=std::move(removed);return {};}
        }
        if(pc_drive&&!detection.checked_direct) {
            auto items=std::make_shared<std::vector<PcDirectPlay>>();
            auto rc=ListPcDirectPlay(status.generation,*items,&detection.cancel);
            if(R_FAILED(rc))nexus::Log("pc-startup-direct-play",rc);
            else if(!items->empty()){detection.direct=std::move(items);return {};}
        }
        auto scan = std::make_shared<UsbImportScan>();
        if (R_FAILED(ScanUsbImports(nullptr,*scan,status.generation,&detection.cancel,false)) || !scan->complete || Stopped()) return {};
        nexus::Log("pc-library-boot-map",exchange::SaveBootMap(*scan,detection.cancel));
        if(!Stopped())nexus::Log("usb-library-ticket-backup",BackupBootTickets(*scan,detection.cancel));
        if(!pc_drive||Stopped())return {};
        SelectNewFamilies(*scan);
        return scan->titles.empty() ? nullptr : scan;
    };
    detection.ready = detect();
    detection.done.store(true,std::memory_order_release);
}

void JoinDetection() {
    if (!detection.started) return;
    const auto waited = threadWaitForExit(&detection.thread);
    if (R_FAILED(waited)) fatalThrow(waited);
    const auto closed = threadClose(&detection.thread);
    if (R_FAILED(closed)) fatalThrow(closed);
    detection.started = false;
}
}

void StartPcInstallDetection() {
    if (detection.attempted || !nexus::lifecycle::CanPoll()) return;
    detection.attempted = true;
    if (App::IsApplet()) return;
    detection.cancel.store(false);
    if (R_FAILED(utils::CreateThread(&detection.thread,DetectPcInstalls,nullptr,256*1024))) return;
    if (R_FAILED(threadStart(&detection.thread))) { threadClose(&detection.thread); return; }
    detection.started = true;
}
std::shared_ptr<UsbImportScan> TakeDetectedPcInstalls() {
    if (!detection.started || !detection.done.load(std::memory_order_acquire)) return {};
    // The worker may finish between the three foreground dispatch calls.
    if (detection.removals || detection.direct) return {};
    JoinDetection();
    auto scan = std::move(detection.ready);
    if (!scan || Stopped()) return {};
    nexus::Client usb;
    if (R_FAILED(usb.Check(scan->generation))) return {};
    return scan;
}
std::shared_ptr<std::vector<PcRemoval>> TakeDetectedPcRemovals(){
    if(!detection.started||!detection.done.load(std::memory_order_acquire)||!detection.removals)return {};
    JoinDetection();
    auto receipts=std::move(detection.removals);
    nexus::Client usb;
    if(Stopped()||R_FAILED(usb.Check(receipts->front().generation)))return {};
    return receipts;
}
std::shared_ptr<std::vector<PcDirectPlay>> TakeDetectedDirectPlay(){
    if(!detection.started || !detection.done.load(std::memory_order_acquire) || !detection.direct)return {};
    JoinDetection();
    auto items=std::move(detection.direct);nexus::Client usb;
    if(Stopped() || R_FAILED(usb.Check(items->front().generation)))return {};
    detection.checked_direct=true;
    return items;
}
void ResumePcInstallDetection(){
    if(!detection.started){detection.checked_removals=true;detection.attempted=false;}
}
void CancelUsbLibraryStartupCheck() { detection.cancel.store(true); }
void StopUsbLibraryStartupCheck() {
    detection.attempted = true;
    CancelUsbLibraryStartupCheck();
    JoinDetection();
    detection.ready.reset();
    detection.removals.reset();
    detection.direct.reset();
}
}
