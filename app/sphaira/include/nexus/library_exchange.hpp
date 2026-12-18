// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "nexus/game_cleanup.hpp"
#include <optional>
#include "nexus/port_manager.hpp"
#include "nexus/usb_import_scan.hpp"
namespace sphaira::nexusapp::exchange {
Result SaveBootMap(const UsbImportScan&,const std::atomic_bool&);
void ResolveNames(std::vector<Game>&);
void InvalidateConnection();
Result PrepareConnection(ui::ProgressBox*,u64 generation,const std::string& ticket_result={});
Result SaveModContents(ui::ProgressBox*,u64 generation);
bool IsModGame(u64 id);
bool StartPairedRemoval(std::string_view selector);
bool PairedRemovalBusy();
std::string PairedRemovalStatus(std::string_view id);
std::optional<CleanupItem> TakePairedRemoval();
void FinishPairedRemoval(std::string result);
void CancelPendingRemoval();
struct Request { std::string filename; CleanupItem item; std::shared_ptr<const nexusports::Port> nro{}; };
std::vector<Request> Requests();
bool Consume(const Request&);
std::optional<Request> ValidateWifiRequest(std::string_view name);
void QueueWifiReview(Request request);
bool WifiReviewPending();
std::optional<Request> TakeWifiReview();
}
