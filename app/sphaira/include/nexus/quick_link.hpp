// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <vector>

namespace nexus::quick_link {
// Compare the header, middle and tail through two independent read paths.
// This checks routing and catches common mismatches; it is not a whole-file digest.
template<class A,class B>
std::uint32_t Compare(std::uint64_t length,A read_a,B read_b,std::uint32_t mismatch) {
    if (!length) return 0;
    constexpr std::uint64_t window=4096;
    const auto width=static_cast<std::size_t>(std::min(length,window));
    std::vector<std::uint8_t> a(width),b(width);
    const std::array<std::uint64_t,3> offsets{0,(length-width)/2,length-width};
    std::uint64_t previous_end=0;
    for (auto offset:offsets) {
        const auto end=offset+width;
        const auto begin=std::max(offset,previous_end);
        if (begin>=end) continue;
        const auto count=static_cast<std::size_t>(end-begin);
        if (const auto rc=read_a(begin,a.data(),count)) return rc;
        if (const auto rc=read_b(begin,b.data(),count)) return rc;
        if (std::memcmp(a.data(),b.data(),count)) return mismatch;
        previous_end=end;
    }
    return 0;
}
}
