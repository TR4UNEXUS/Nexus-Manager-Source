// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <switch.h>
#include "nexus/wifi_link.hpp"
namespace sphaira::ui {struct ProgressBox;}
namespace nexus::pairedcleanup {
void Reset();
bool Request(std::string_view op,std::string_view path,u64 size,const wifi::Read&,const wifi::Send&);
Result Run(sphaira::ui::ProgressBox*,const std::string& nonce,bool scan,std::string& detail);
}
