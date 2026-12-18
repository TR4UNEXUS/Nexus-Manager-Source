// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "network_sd_member.hpp"
namespace nexus_sdnet {
inline constexpr unsigned ApprovedNetworkCapability=0x10;
inline constexpr unsigned AuthHeaderBytes=0xc00;
inline constexpr char ApprovalDirectory[]="/config/nexusmanager/network-verified";
// A local receipt follows full member verification against CNMT. The NAS
// never supplies receipts. Do not store paths, passwords or keys in them.
struct Approval {
    char magic[8];
    Member member;
    std::uint8_t digest[32], header[32];
};
static_assert(sizeof(Approval)==152);
inline bool Matches(const Approval& p,const Member& m,const void* header,const void* expected=nullptr) {
    constexpr std::uint8_t zero[32]{};
    return Valid(m,m.content) && !std::memcmp(p.magic,"NXVER01",8) &&
        !std::memcmp(&p.member,&m,sizeof(m)) && std::memcmp(p.digest,zero,16) &&
        !std::memcmp(p.digest,m.content,16) && !std::memcmp(p.header,header,32) &&
        std::memcmp(p.header,zero,32) && (!expected || !std::memcmp(p.digest,expected,32));
}
inline void ApprovalPath(char (&path)[160],const Member& m){
    constexpr char hex[]="0123456789abcdef";
    std::memcpy(path,ApprovalDirectory,sizeof(ApprovalDirectory)-1);
    auto* pos=path+sizeof(ApprovalDirectory)-1;
    *pos++='/';
    for(auto b:m.content){*pos++=hex[b>>4];*pos++=hex[b&15];}
    *pos++='-';
    for(auto b:m.route){*pos++=hex[b>>4];*pos++=hex[b&15];}
    std::memcpy(pos,".bin",5);
    static_assert(sizeof(ApprovalDirectory)+102<=sizeof(path));
}
}
