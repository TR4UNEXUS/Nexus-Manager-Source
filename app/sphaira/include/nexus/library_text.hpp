// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "nexus/utf8.hpp"
#include <algorithm>
#include <string>

namespace nexus::librarytext {
// Never repair a lookup key. A different spelling could refer to a different file.
inline bool Exact(std::string_view value) {
    return files::Utf8(value) && std::none_of(value.begin(),value.end(),
        [](unsigned char c){return c < 32 || c == 127;});
}

// Clip only display strings. Never shorten or normalize a path to fit a route.
inline std::string_view Prefix(std::string_view text,std::size_t bytes) {
    if(bytes>=text.size())return text;
    while(bytes && (static_cast<unsigned char>(text[bytes])&0xc0)==0x80)--bytes;
    return text.substr(0,bytes);
}

// Some older metadata contains isolated Windows-1252 bytes inside UTF-8 names.
// Decode only the invalid bytes, never an entire mixed-language name.
inline std::string Display(std::string_view value) {
    if (Exact(value)) return std::string(value);
    constexpr std::uint16_t punctuation[] = {
        0x20ac,0xfffd,0x201a,0x0192,0x201e,0x2026,0x2020,0x2021,
        0x02c6,0x2030,0x0160,0x2039,0x0152,0xfffd,0x017d,0xfffd,
        0xfffd,0x2018,0x2019,0x201c,0x201d,0x2022,0x2013,0x2014,
        0x02dc,0x2122,0x0161,0x203a,0x0153,0xfffd,0x017e,0x0178
    };
    std::string out;
    out.reserve(value.size());
    while (!value.empty()) {
        const auto c = static_cast<unsigned char>(value.front());
        if (c < 128) {
            out += (c < 32 || c == 127) ? ' ' : value.front();
            value.remove_prefix(1);
            continue;
        }
        const std::size_t width = c < 0xe0 ? 2 : c < 0xf0 ? 3 : 4;
        if (width <= value.size() && files::Utf8(value.substr(0,width))) {
            out.append(value.substr(0,width));
            value.remove_prefix(width);
            continue;
        }
        const auto cp = c < 0xa0 ? punctuation[c-0x80] : c;
        if (cp < 0x800) out += static_cast<char>(0xc0 | (cp >> 6));
        else {
            out += static_cast<char>(0xe0 | (cp >> 12));
            out += static_cast<char>(0x80 | ((cp >> 6) & 63));
        }
        out += static_cast<char>(0x80 | (cp & 63));
        value.remove_prefix(1);
    }
    return out;
}
}
