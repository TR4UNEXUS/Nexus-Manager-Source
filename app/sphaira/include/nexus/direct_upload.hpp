#pragma once
#include "nexus/wifi_link.hpp"
#include "nexus/paired_removal.hpp"
#include <switch.h>
namespace nexus::directupload {
struct Link { std::string folder; u64 family{},generation{}; bool mod{},remove_mod{},paste{},remove_file{},cleanup_scan{},cleanup_apply{},save_job{},save_read{},network_job{},network_read{}; };
extern sphaira::nexusapp::exchange::PairedRemoval<Link> links;
bool Transfer(std::string_view op,std::string_view path,u64 size,u64 generation,const wifi::Read&,const wifi::Send&);
}
