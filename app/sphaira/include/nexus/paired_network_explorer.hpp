// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <switch.h>
#include <string>
#include <string_view>
namespace sphaira::ui { class ProgressBox; }
namespace sphaira::devoptab {
bool PairedNetworkAvailable();
bool PairedNetworkSdAvailable();
void ClearPairedNetwork();
std::string NetworkReport(std::string_view nonce);
Result RunNetworkExplorer(ui::ProgressBox*,const std::string& request,u64 generation,std::string& detail);
}
