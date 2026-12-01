#pragma once
#include "nexus/wifi_link.hpp"
#include <switch.h>
namespace sphaira::ui {class ProgressBox;}
namespace sphaira::nexusfiles {
bool BrowserRequest(std::string_view op,std::string_view path,u64 size,const nexus::wifi::Read&,const nexus::wifi::Send&);
Result PasteFromPc(ui::ProgressBox*,const std::string& spec,std::string& detail);
Result RemoveFromPc(ui::ProgressBox*,const std::string& spec,std::string& detail);
}

