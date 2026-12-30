// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <switch.h>
#include "nexus/routing_backup_core.hpp"
#include "nexus/usb_library_health.hpp"
namespace sphaira::ui {class ProgressBox;}
namespace sphaira::nexusapp {
Result QueryConsoleRoutingBackup(nexus::routing_backup::Status&);
Result CheckpointConsoleRoutingBackup();
Result QueryConsoleRoutingBackupDiagnostic(nexus::routing_backup::Diagnostic&);
std::string ConsoleRoutingBackupReason(Result expected_result=0);
Result ConfirmConsoleRoutingBackup(u64& sequence);
Result InspectUsbLibrary(nexus::library::State& state);
std::string UsbLibraryAdvice(nexus::library::State state);
Result ReadConsoleRoutingBackup(ui::ProgressBox*,nexus::repair::Snapshot&,nexus::routing_backup::Status&);
Result MissingRoutingWithConsoleBackup(bool& available);
void DisplayConsoleRoutingBackup();
void PollAutomaticRoutingBackup();
void StopAutomaticRoutingBackup();
void BackupConsoleRoutingAfterChange();
}
