// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "nexus/index_repair_core.hpp"

namespace nexus::library {
// Never turn an unreadable index into permission to replace an existing backup.
enum class State : std::uint32_t { New, Empty, Partial, Damaged, MissingLinks, Ready, Restore };
constexpr std::uint32_t NoGames=505u | (930u<<9);
constexpr std::uint32_t Incomplete=505u | (931u<<9);
constexpr std::uint32_t NeedsRestore=505u | (932u<<9);
inline State Inspect(const repair::Snapshot& files) {
    unsigned count{};
    for(const auto& f:files)count+=f.exists;
    repair::Indexes db;
    if(!repair::Decode(files,db))return State::Damaged;
    if(!count)return State::New;
    if(count!=3)return State::Partial;
    if(db.titles.empty()&&db.mappings.empty()&&db.content.empty())return State::Empty;
    if(db.titles.size()!=db.mappings.size())return State::MissingLinks;
    for(const auto& [id,alias]:db.titles){
        if(id==alias)return State::Damaged;
        auto m=db.mappings.find(id);
        if(m==db.mappings.end())return State::MissingLinks;
        for(const auto& ref:m->second)
            if(!recovery::Nonzero(ref)||!db.content.contains(ref))return State::MissingLinks;
    }
    // A USB update can belong to a base installed on the physical SD card.
    return State::Ready;
}
inline State Resolve(State state,bool saved,bool remnants){
    if(state==State::New && saved)return State::Restore;
    if(state==State::New && remnants)return State::Partial;
    return state;
}
inline std::uint32_t BeforeBackup(State state){
    if(state==State::Ready)return 0;
    if(state==State::New||state==State::Empty)return NoGames;
    return Incomplete;
}
inline std::uint32_t BeforeLink(State state){
    if(state==State::Restore)return NeedsRestore;
    if(state==State::Partial||state==State::Damaged)return Incomplete;
    // Structurally valid, incomplete rows are checked against the selected
    // USB record before reuse. No implicit restore of a different library.
    return 0;
}
} // namespace nexus::library
