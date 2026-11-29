// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "nexus/package_reference.hpp"
#include <algorithm>
#include <string_view>

namespace nexus::package_playback {
enum class Support { Ready, NoDrive, DriveChanged, ReaderMissing, BlocksMissing };

// The running service is the authority. Bit 0 negotiates transfer size only.
template<class Status>
constexpr Support Check(const Status& status, std::uint64_t generation, bool blocks = false) {
    if (!status.Available()) return Support::NoDrive;
    if (!generation || status.generation != generation) return Support::DriveChanged;
    if (!(status.reserved & package_reference::RawCapability)) return Support::ReaderMissing;
    if (blocks && !(status.reserved & package_reference::BlockCapability)) return Support::BlocksMissing;
    return Support::Ready;
}

// This check explains a boot mismatch without granting any runtime capability.
inline bool RecognizedSdModule(std::string_view module, std::string_view receipt) {
    constexpr std::string_view first_reader = "5e8cf90fba320f9ff3ab73ea19d667869f654a11129cd9f48a62d2d880ff3008";
    if (module.size() != 64 || !std::all_of(module.begin(), module.end(), [](char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
    })) return false;
    if (module == first_reader) return true;
    if (receipt.ends_with('\n')) receipt.remove_suffix(1);
    if (receipt.ends_with('\r')) receipt.remove_suffix(1);
    return receipt == module;
}
}
