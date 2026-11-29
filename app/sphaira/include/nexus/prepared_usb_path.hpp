// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <charconv>
#include <string_view>
#include <cstdint>

namespace nexus::prepared_paths {
inline constexpr std::string_view Prefix = ".nexus-prep-";

inline bool Hex(std::string_view s) {
    return s.find_first_not_of("0123456789abcdefABCDEF") == s.npos;
}

// Only Manager's private temporary files in a registered content shard.
// They are never valid game packages, registered NCAs or package-link markers.
inline bool Parse(std::string_view path, std::string_view& id, std::uint64_t& pid) {
    constexpr std::string_view root = "/registered/";
    if (!path.starts_with(root)) return false;
    path.remove_prefix(root.size());
    if (path.size() < 9 || !Hex(path.substr(0,8)) || path[8] != '/') return false;
    path.remove_prefix(9);
    if (!path.starts_with(Prefix)) return false;
    path.remove_prefix(Prefix.size());
    if (path.size() != 32+1+16+1+16+4 || path[32] != '-' || path[49] != '-' ||
        !path.ends_with(".tmp") || !Hex(path.substr(0,32)) || !Hex(path.substr(33,16)) ||
        !Hex(path.substr(50,16))) return false;
    id = path.substr(0,32);
    auto parsed = std::from_chars(path.data()+33, path.data()+49, pid, 16);
    return parsed.ec == std::errc{} && parsed.ptr == path.data()+49 && pid != 0;
}
}
