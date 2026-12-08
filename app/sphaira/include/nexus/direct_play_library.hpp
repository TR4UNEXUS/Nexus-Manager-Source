// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "nexus/linked_game_folder.hpp"
#include <map>

namespace nexus::direct_play {
struct Record { std::uint64_t app,id; std::uint32_t version; std::uint8_t type; };
struct Game {
    std::string name;
    std::vector<files::Entry> packages;
    struct Revision {std::uint32_t version{};std::set<size_t> sources;};
    std::map<std::pair<std::uint8_t,std::uint64_t>,Revision> versions;
    std::vector<files::Entry> CurrentPackages()const{
        std::set<size_t> indices;
        for(const auto& [key,r]:versions)indices.insert(r.sources.begin(),r.sources.end());
        std::vector<files::Entry> result;
        for(const auto i:indices)result.push_back(packages[i]);
        return result;
    }
};
struct Library {
    std::map<std::uint64_t,Game> games;
    std::vector<std::string> skipped;
    bool Add(const files::Entry& file,const std::vector<Record>& records,const std::string& name){
        if(records.empty())return false;
        const auto owner=records.front().app;
        if(!owner || std::any_of(records.begin(),records.end(),[&](const auto& r){return r.app!=owner;}))return false;
        auto& game=games[owner];
        const auto index=game.packages.size();game.packages.push_back(file);
        for(const auto& r:records){
            auto& revision=game.versions[{r.type,r.id}];
            if(r.version>revision.version){revision.version=r.version;revision.sources.clear();}
            if(r.version==revision.version)revision.sources.insert(index);
            if(game.name.empty() || r.type==0x80)game.name=name;
        }
        return true;
    }
};
inline bool SkipDirectory(std::string_view name,bool local,bool sd){
    if(name.empty() || name.front()=='.' || name.front()=='$')return true;
    // A share or USB drive can legitimately have a library named Switch.
    if(package::EqualAscii(name,"switch"))return sd;
    return local && linked_folder::Excluded(name);
}
// Discovery has its own traversal: a library may be flat or nested arbitrarily.
// Keep the user's selected directory as the boundary and never follow links.
template<class List,class Check>
std::uint32_t Find(const std::string& root,bool local,bool sd,std::vector<files::Entry>& output,
                   List list,Check check,std::uint32_t invalid){
    output.clear();
    if(!files::Canonical(root))return invalid;
    std::vector<std::string> directories{root};
    std::vector<files::Entry> found;
    size_t inspected=0;
    for(size_t i=0;i<directories.size();++i){
        if(auto rc=check())return rc;
        const auto path=directories[i];
        std::vector<files::Entry> entries;
        if(auto rc=list(path,entries))return rc;
        for(auto& e:entries){
            if(++inspected>131072 || !files::Canonical(e.path) || e.path==path || files::Parent(e.path)!=path)return invalid;
            const auto leaf=files::Leaf(e.path);
            if(e.directory){
                if(SkipDirectory(leaf,local,sd))continue;
                if(directories.size()>=8192)return invalid;
                directories.push_back(e.path);
            }else if(package::Supported(e.path) || package::SplitPart(e.path)){
                if(found.size()>=8192)return invalid;
                found.push_back(std::move(e));
            }
        }
    }
    std::sort(found.begin(),found.end(),[](const auto& a,const auto& b){return a.path<b.path;});
    output.swap(found);return 0;
}
}
