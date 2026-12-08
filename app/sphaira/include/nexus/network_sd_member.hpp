// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <cstring>
namespace nexus_sdnet {
struct Member {
    char magic[8];
    std::uint8_t content[16], route[32];
    std::uint64_t package_size, offset, size;
};
static_assert(sizeof(Member)==80);
// Keep the original encrypted header at offset zero for native SD rights queries.
inline constexpr std::uint64_t HeaderBytes=0x4000, FileBytes=HeaderBytes+sizeof(Member);
inline bool Valid(const Member& m,const void* id) {
    return std::memcmp(m.magic,"NXSDNET1",8)==0 && std::memcmp(m.content,id,16)==0 &&
           m.size>=0xc00 && m.package_size<=INT64_MAX && m.offset<=m.package_size && m.size<=m.package_size-m.offset;
}
inline bool Make(Member& m,const char* path,const void* id,std::uint64_t total,std::uint64_t at,std::uint64_t size) {
    constexpr char prefix[]="/.nexus-netplay/";
    constexpr auto n=sizeof(prefix)-1;
    if (!path || std::strlen(path)!=n+68 || std::strncmp(path,prefix,n) ||
        (std::strcmp(path+n+64,".nsp") && std::strcmp(path+n+64,".xci"))) return false;
    m={};
    auto digit=[](char c){return c>='0' && c<='9'?c-'0':c>='a' && c<='f'?c-'a'+10:-1;};
    for(unsigned i=0;i<32;i++){
        const int a=digit(path[n+2*i]),b=digit(path[n+2*i+1]);if(a<0 || b<0)return false;
        m.route[i]=static_cast<std::uint8_t>(a*16+b);
    }
    std::memcpy(m.magic,"NXSDNET1",8);std::memcpy(m.content,id,16);
    m.package_size=total;m.offset=at;m.size=size;return Valid(m,id);
}
}
