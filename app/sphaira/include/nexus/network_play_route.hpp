// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>

namespace netplay {
inline constexpr char Directory[] = "sdmc:/config/nexusmanager/netplay";
inline constexpr char Prefix[] = "/.nexus-netplay/";
inline constexpr unsigned Sample = 4096;
inline constexpr unsigned Chunk = 131072;
struct Route {
    uint64_t size;
    uint32_t version, nfs;
    char profile[65], host[254], share[256], user[129], domain[129], path[1024];
    unsigned char fingerprint[32];
};
struct Request { unsigned char id[32]; uint64_t offset; };
static_assert(sizeof(Request)==40 && sizeof(Route)==1912);
template<size_t N> bool Set(char (&out)[N],std::string_view text) {
    if (text.size()>=N || text.find('\0')!=text.npos) return false;
    std::memcpy(out,text.data(),text.size());
    out[text.size()]=0;
    return true;
}
inline bool Key(std::string_view text) {
    if (text.size()!=64) return false;
    for (char c:text) if (!(c>='0' && c<='9') && !(c>='a' && c<='f')) return false;
    return true;
}
inline std::string Hex(const unsigned char *p) {
    constexpr char digits[]="0123456789abcdef";
    std::string s(64,'0');
    for (size_t i=0;i<32;i++) {s[i*2]=digits[p[i]>>4];s[i*2+1]=digits[p[i]&15];}
    return s;
}
// Version 1 records remain byte-for-byte compatible with existing network links.
inline bool OnSd(const Route& r) { return r.version==2 && r.nfs==2; }
inline bool SdPackagePath(std::string_view path) {
    std::string lower(path);
    for(auto& c:lower)if(c>='A' && c<='Z')c=char(c-'A'+'a');
    if(lower.size()<4 || (lower.compare(lower.size()-4,4,".nsp") && lower.compare(lower.size()-4,4,".xci")))return false;
    if(lower.find(':')!=lower.npos)return false;
    for(auto system:{"/atmosphere/","/bootloader/","/config/","/emummc/","/nintendo/","/private/","/switch/"})
        if(lower.rfind(system,0)==0)return false;
    return true;
}
inline bool Sane(const Route& r) {
    if((!OnSd(r) && (r.version!=1 || r.nfs>1)) || r.size<Sample || r.size>INT64_MAX) return false;
    if(r.host[sizeof(r.host)-1] || r.profile[sizeof(r.profile)-1] || r.share[sizeof(r.share)-1] ||
       r.user[sizeof(r.user)-1] || r.domain[sizeof(r.domain)-1] || r.path[sizeof(r.path)-1]) return false;
    if(r.path[0]!='/')return false;
    if(OnSd(r)) {
        if(r.host[0] || r.profile[0] || r.share[0] || r.user[0] || r.domain[0] || !SdPackagePath(r.path))return false;
    } else if(!r.host[0] || !r.profile[0] || !r.share[0])return false;
    std::string_view path(r.path);
    for(size_t i=1;i<=path.size();) {
        auto end=path.find('/',i);
        auto part=path.substr(i,end-i);
        if(part.empty() || part=="." || part==".." || part.find('\\')!=part.npos) return false;
        if(end==path.npos)break;
        i=end+1;
    }
    return true;
}
template<class Read,class Digest>
bool Fingerprint(uint64_t size, Read read, Digest& hash) {
    if(size<Sample) return false;
    unsigned char data[Sample];
    for (auto at:{uint64_t{0},(size-Sample)/2,size-Sample}) {
        if(!read(at,data,Sample))return false;
        hash(data,Sample);
    }
    return true;
}
}
