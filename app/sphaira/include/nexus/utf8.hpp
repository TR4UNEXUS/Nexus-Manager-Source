// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <string_view>
namespace nexus::files {
inline bool Utf8(std::string_view s){
    for(std::size_t i=0;i<s.size();){const auto c=static_cast<unsigned char>(s[i++]);if(c<128)continue;
        unsigned count{};std::uint32_t value{},minimum{};
        if(c>=0xc2&&c<=0xdf){count=1;value=c&31;minimum=0x80;}
        else if(c>=0xe0&&c<=0xef){count=2;value=c&15;minimum=0x800;}
        else if(c>=0xf0&&c<=0xf4){count=3;value=c&7;minimum=0x10000;}else return false;
        if(count>s.size()-i)return false;
        while(count--){const auto next=static_cast<unsigned char>(s[i++]);if((next&0xc0)!=0x80)return false;value=(value<<6)|(next&63);}
        if(value<minimum||value>0x10ffff||(value>=0xd800&&value<=0xdfff))return false;
    }return true;
}
}
