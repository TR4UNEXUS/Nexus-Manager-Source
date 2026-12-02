// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "nexus/network_rate.hpp"
#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>

namespace nexus::wifi::activity {
struct Queue {
    unsigned index{}, count{};
    std::string Label() const {
        return count ? std::to_string(index)+"/"+std::to_string(count) : std::string{};
    }
};
// Older clients leave the operation argument untouched. New clients prefix it
// only after HELLO has confirmed support, including for game artwork uploads.
inline bool ParseQueue(std::string_view& argument, Queue& queue) {
    if (!argument.starts_with("queue1/")) return true;
    auto rest=argument.substr(7);
    auto number=[&](unsigned& out) {
        auto slash=rest.find('/');
        if (slash==rest.npos || !slash) return false;
        auto end=rest.data()+slash;
        auto parsed=std::from_chars(rest.data(),end,out);
        rest.remove_prefix(slash+1);
        return parsed.ec==std::errc{} && parsed.ptr==end && out!=0;
    };
    Queue value{};
    if (!number(value.index) || !number(value.count) || value.index>value.count) return false;
    queue=value;
    argument=rest;
    return true;
}
enum class Phase { Idle, Preparing, Receiving, Sending, Checking, Finishing, Complete, Interrupted };
struct File {
    std::string name,operation;
    Queue queue;
    std::uint64_t bytes{},size{};
    network::RateSample rate;
    Phase phase=Phase::Idle;
};
inline auto Now() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
class Monitor {
    std::mutex mutex;
    File file;
    network::RateMeter rate;
public:
    void Reset() { std::scoped_lock lock(mutex); file={}; rate.End(); }
    void Begin(std::string name,std::string operation,Queue queue,std::uint64_t size) {
        std::scoped_lock lock(mutex);
        file={std::move(name),std::move(operation),queue,0,size,{},Phase::Preparing};
        rate.End();
    }
    void Title(const std::string& name) {
        std::scoped_lock lock(mutex);
        if (!name.empty() && file.phase==Phase::Preparing) file.name=name;
    }
    void Start(Phase phase,std::uint64_t now=Now()) {
        std::scoped_lock lock(mutex);
        if (file.phase!=Phase::Preparing) return;
        file.phase=phase; rate.Begin(now);
    }
    void StartSending(std::uint64_t size,std::uint64_t now=Now()) {
        std::scoped_lock lock(mutex);
        if(file.phase!=Phase::Preparing)return;
        file.phase=Phase::Sending;file.size=size;rate.Begin(now);
    }
    void Advance(std::uint64_t bytes) {
        std::scoped_lock lock(mutex);
        if (file.phase!=Phase::Receiving && file.phase!=Phase::Sending && file.phase!=Phase::Checking) return;
        bytes=std::min(bytes,file.size-file.bytes);
        file.bytes+=bytes; rate.Add(bytes);
        if (file.bytes==file.size) file.phase=Phase::Finishing;
    }
    void End(bool success) {
        std::scoped_lock lock(mutex);
        if (file.phase==Phase::Idle) return;
        file.phase=success && file.bytes==file.size ? Phase::Complete : Phase::Interrupted;
        rate.End();
    }
    File Read(std::uint64_t now=Now()) {
        std::scoped_lock lock(mutex);
        file.rate=rate.Sample(now);
        return file;
    }
};
inline Monitor& Current() { static Monitor instance; return instance; }
inline std::string_view Operation(std::string_view verb) {
    if (verb=="DIRECTFILE") return "Direct Play";
    if (verb=="GAME" || verb=="GAMESDCARD" || verb=="GAMEUSERCARD") return "Game install";
    if (verb=="MODFILE") return "Mod upload";
    if (verb=="FILEPUT") return "File upload";
    if (verb=="PORTSD" || verb=="PORTUSB") return "Homebrew upload";
    if (verb=="INDEXFILE") return "Library export";
    if (verb=="SAVEGET") return "Save backup";
    if (verb=="SAVEPUT") return "Save upload";
    return {};
}
inline std::string_view DisplayName(std::string_view verb,std::string_view path) {
    if (verb=="DIRECTFILE") {
        auto slash=path.find('/');
        if (slash!=path.npos) {
            auto family=path.substr(0,slash),rest=path.substr(slash+1);
            auto folder=rest.substr(0,rest.find('/'));
            auto suffix=std::string(" [")+std::string(family)+"]";
            if (folder.size()>suffix.size() && folder.ends_with(suffix)) folder.remove_suffix(suffix.size());
            if (!folder.empty()) return folder;
        }
    }
    auto slash=path.find_last_of("/\\");
    return slash==path.npos ? path : path.substr(slash+1);
}
}
