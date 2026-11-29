// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "nexus/nx_Client.hpp"
#include <array>
#include <cstdio>
#include <functional>
#include <mutex>

namespace nexus {
// Files 0..3 contain only transient index metadata. File 4 is the staged .nxi.
class IndexWorkspace {
    static constexpr u64 Segment = 1ULL<<30;
    static constexpr u64 Fat32MaxFile = UINT32_MAX;
    struct Local { FILE* file{}; u64 segment{}; };
    Client& usb;
    const u64 generation;
    std::string final;
    u64 pid{},sd_remaining{},usb_remaining{};
    std::array<u64,5> lengths{};
    std::array<Local,4> local{};
    struct Owned {std::string path;bool on_sd;};
    std::vector<Owned> owned;
    std::unique_lock<std::mutex> writer;
    bool scratch_sd{},published{},durable{},no_space{},fat_limit{};
    std::string Temp(unsigned file,u64 part) const;
    Result Transfer(bool write,unsigned file,u64 offset,void* data,size_t n);
    Result NewFile(unsigned file,const std::string& path);
    Result SD(bool write,unsigned file,u64 part,const std::string& path,u64 offset,void* data,size_t n);
    Result Recover();
public:
    IndexWorkspace(Client&,u64,std::string);
    ~IndexWorkspace();
    Result Begin(u64 stored);
    Result Read(unsigned file,uint64_t offset,void* data,size_t n){return Transfer(false,file,offset,data,n);}
    Result Write(unsigned file,uint64_t offset,const void* data,size_t n){return Transfer(true,file,offset,const_cast<void*>(data),n);}
    Result Seal(u64 length);
    Result Publish();
    // The predicate checks the published identity both before and after
    // relocating it to a private name. Only this writer's publication qualifies.
    using IdentityCheck=std::function<Result(const std::string&,bool full,bool& match)>;
    Result DiscardRejected(const IdentityCheck& identity);
    bool SpaceError() const{return no_space;}
    bool FatLimit() const{return fat_limit;}
    bool Published() const{return published;}
};
}
