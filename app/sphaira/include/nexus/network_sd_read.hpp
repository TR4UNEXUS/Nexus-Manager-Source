// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "nexus/network_sd_member.hpp"
#include "nexus/nx_Client.hpp"
namespace nexus::sdnet {
inline bool Supported(){
    // SD-hosted network links are read through nx:nplay. Do not use the USB
    // status service here: it can report unavailable when no USB drive is
    // attached, even though the network reader is running correctly.
    Service reader{};
    if(R_FAILED(smGetService(&reader,"nx:nplay")))return false;
    serviceClose(&reader);
    return true;
}
inline Result Read(const nexus_sdnet::Member& m,u64 at,void* data,size_t length){
    R_UNLESS(at<=m.size && length<=m.size-at,Invalid);
    Service reader{};R_TRY(smGetService(&reader,"nx:nplay"));
    ON_SCOPE_EXIT(serviceClose(&reader));
    struct {u8 id[32];u64 offset;} req{};std::memcpy(req.id,m.route,32);
    auto* dest=static_cast<u8*>(data);
    while(length){
        auto count=std::min<size_t>(length,128*1024);u64 got{};req.offset=m.offset+at;
        R_TRY(serviceDispatchInOut(&reader,1,req,got,.buffer_attrs={SfBufferAttr_HipcMapAlias|SfBufferAttr_Out},.buffers={{dest,count}}));
        R_UNLESS(got==count,Unavailable);dest+=count;at+=count;length-=count;
    }
    return 0;
}
}
