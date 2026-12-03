#pragma once
#include <atomic>
#include "nexus/shared_library_format.hpp"
#include "nexus/usb_import_scan.hpp"

namespace sphaira::nexusapp {
Result SaveAutomaticLibrary(const UsbImportScan&, const std::atomic_bool&,const std::map<u64,std::string>& names);
Result ReadAutomaticLibrary(u64 generation, nexus::sharedlibrary::Games&,size_t& damaged);
}
