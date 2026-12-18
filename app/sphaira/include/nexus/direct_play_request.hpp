#pragma once
#include "nexus/direct_play_limits.hpp"
#include <algorithm>
#include <charconv>
#include <cstdint>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace nexus::directplay {
constexpr size_t HeaderSize = 6 + 17 + 33;
constexpr size_t MaxBytes = HeaderSize + 256 + MaxPackages * (20 + 1 + 255 + 1);
struct File { uint64_t size; std::string path; };
struct Request { std::string folder; std::vector<File> files; };

inline bool Hex(std::string_view s) {
    return std::all_of(s.begin(),s.end(),[](char c){return (c>='0'&&c<='9')||(c>='A'&&c<='F')||(c>='a'&&c<='f');});
}
inline bool Header(std::string_view data,std::string_view family) {
    return data.size()>=HeaderSize && data.starts_with("NXDP1\n") && family.size()==16 &&
        Hex(family) && data.substr(6,16)==family && data[22]=='\n' && Hex(data.substr(23,32)) && data[55]=='\n';
}
inline bool SafePath(std::string_view path) {
    if (!path.starts_with("/Games/") || path.size()>255 || path.ends_with('/')) return false;
    for (size_t at=1;at<path.size();) {
        auto end=path.find('/',at);
        auto part=path.substr(at,end==path.npos?end:end-at);
        if(part.empty() || part.front()=='.' || part.find_first_of("\\:<>\"|?*")!=part.npos ||
           std::any_of(part.begin(),part.end(),[](unsigned char c){return c<32 || c==127;})) return false;
        if(end==path.npos) break;
        at=end+1;
    }
    return true;
}
inline bool Parse(std::string_view data,std::string_view family,Request& output) {
    output={};
    if(data.size()>MaxBytes || !Header(data,family)) return false;
    data.remove_prefix(HeaderSize);
    auto line=[&](std::string_view& s){
        auto end=data.find('\n'); if(end==data.npos)return false;
        s=data.substr(0,end);data.remove_prefix(end+1);return true;
    };
    std::string_view folder;
    if(!line(folder) || !SafePath(folder) || folder.find('/',7)!=folder.npos) return false;
    Request result{std::string(folder),{}};
    std::set<std::string> seen;
    while(!data.empty()) {
        std::string_view row;
        if(!line(row) || result.files.size()>=MaxPackages) return false;
        auto tab=row.find('\t'); if(tab==row.npos) return false;
        uint64_t size{};
        const auto [end,error]=std::from_chars(row.data(),row.data()+tab,size);
        if(error!=std::errc{} || end!=row.data()+tab || !size || size>INT64_MAX) return false;
        auto path=row.substr(tab+1);
        if(!SafePath(path) || !path.starts_with(folder) || path.size()<=folder.size()+1 || path[folder.size()]!='/') return false;
        std::string lower(path);
        for(char& c:lower) if(c>='A' && c<='Z') c+=32;
        if(!(lower.ends_with(".nsp") || lower.ends_with(".xci")) || !seen.insert(lower).second) return false;
        result.files.push_back({size,std::string(path)});
    }
    if(result.files.empty()) return false;
    output=std::move(result);return true;
}
}
