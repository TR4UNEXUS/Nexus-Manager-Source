#pragma once
#include "nexus/direct_play_request.hpp"
#include "nexus/file_manager_core.hpp"
#include "nexus/usb_mod_index.hpp"
#include <map>

namespace nexus::sharedlibrary {
constexpr size_t MaxIndex=2*1024*1024;
struct Game {std::string name;bool usb{};std::set<std::string> paths;};
using Games=std::map<uint64_t,Game>;
inline bool Title(std::string_view s,uint64_t& id){
    if(s.size()!=16||!directplay::Hex(s))return false;
    auto result=std::from_chars(s.data(),s.data()+s.size(),id,16);
    return result.ec==std::errc{} && nexus_mod::GameId(id);
}
inline bool Parse(std::string_view data,Games& games){
    games.clear();
    if(data.size()>MaxIndex || !data.starts_with("NXLIB1\n"))return false;
    data.remove_prefix(7);
    while(!data.empty()){
        auto nl=data.find('\n');
        if(nl==data.npos || nl>1024)return false;
        auto row=data.substr(0,nl);data.remove_prefix(nl+1);
        if(row.starts_with("T\t")){
            if(row.size()!=34 || !directplay::Hex(row.substr(2)))return false;
            continue; // The index records rights IDs only. ES verifies the destination's tickets.
        }
        uint64_t id{};
        if(row.size()<20 || row[1]!='\t' || row[18]!='\t' || !Title(row.substr(2,16),id))return false;
        auto value=row.substr(19);
        if(row[0]=='G'){
            if(value.size()<3 || value[1]!='\t' || std::string_view("012?").find(value[0])==value.npos)return false;
            auto name=value.substr(2);
            if(!files::Utf8(name)||std::any_of(name.begin(),name.end(),[](unsigned char c){return c<32||c==127;}))return false;
            auto& game=games[id];game.usb|=value[0]=='2';game.name=name;
        }else if(row[0]=='P'){
            auto i=games.find(id);
            if(i==games.end()||!directplay::SafePath(value)||!files::Canonical(value)||i->second.paths.size()>=directplay::MaxPackages)return false;
            auto lower=files::Fold(std::string(value));
            if(!lower.ends_with(".nsp")&&!lower.ends_with(".xci"))return false;
            i->second.paths.emplace(value);i->second.usb=true;
        }else return false;
        if(games.size()>16384)return false;
    }
    return !games.empty();
}
inline bool Revision(std::string_view s){
    // YYYYMMDD-HHMMSS-<digest prefix>.nxi, sorted lexically by UTC creation time.
    return s.size()==28 && s[8]=='-'&&s[15]=='-'&&s.ends_with(".nxi")&&
        s.substr(0,8).find_first_not_of("0123456789")==s.npos&&s.substr(9,6).find_first_not_of("0123456789")==s.npos&&directplay::Hex(s.substr(16,8));
}
inline bool ModPath(std::string_view path){
    if(!(path.starts_with("romfs/")||path.starts_with("exefs/"))||!files::Canonical("/"+std::string(path)))return false;
    for(size_t at=0;at<path.size();){
        size_t end=path.find('/',at);auto part=path.substr(at,end==path.npos?end:end-at);
        if(part.front()=='.'||part.back()=='.'||part.back()==' ')return false;
        if(end==path.npos)break;
        at=end+1;
    }
    return true;
}
}

