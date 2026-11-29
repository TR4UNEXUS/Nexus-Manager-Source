// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "nexus/nx_Policy.hpp"
#include <array>
#include <cstdint>
#include <cstring>
#include <map>
#include <set>
#include <tuple>
#include <string_view>

namespace nexus::package_reference {
inline constexpr std::uint8_t RawCapability=2, BlockCapability=4, SidecarCapability=8;
enum class Encoding : std::uint8_t { Raw=1, Indexed=2, Sidecar=3 };
using Descriptor=std::array<std::uint8_t,512>;
struct Family {
    struct Choice {std::uint32_t version;size_t index;};
    std::uint64_t application{};
    std::map<std::pair<std::uint8_t,std::uint64_t>,Choice> records;
    std::map<std::tuple<std::uint8_t,std::uint64_t,std::uint32_t>,size_t> seen;
    bool Add(std::uint64_t app,std::uint8_t type,std::uint64_t id,std::uint32_t version,size_t index) {
        if(!app || !id || (application && application!=app))return false;
        if(type!=0x80 && type!=0x81 && type!=0x82 && type!=0x84)return false;
        if(type==0x80 && app!=id)return false;
        if(!seen.emplace(std::tuple{type,id,version},index).second)return false;
        application=app;
        auto [it,fresh]=records.emplace(std::pair{type,id},Choice{version,index});
        if(fresh)return true;
        if(it->second.version<version)it->second={version,index};
        return true;
    }
};

// Wire values are always little endian. This descriptor contains locations and an NCA ID only.
inline bool Encode(std::string_view path,std::uint64_t package_size,std::uint64_t member_offset,
                   std::uint64_t logical_size,const void* content_id,Encoding encoding,Descriptor& out) {
    if(!content_id || !VolumePathValid(path) || path.size()>255 || member_offset>=package_size ||
       logical_size<0xc00 || (encoding==Encoding::Raw && logical_size>package_size-member_offset))return false;
    out={};std::memcpy(out.data(),"NXPKREF1",8);
    switch(encoding) {
        case Encoding::Raw: out[8]=1;break;
        case Encoding::Indexed: out[8]=2;out[12]=1;break;
        case Encoding::Sidecar: out[8]=3;out[12]=2;break;
        default:return false;
    }
    const std::array<std::uint64_t,3> fields{package_size,member_offset,logical_size};
    for(size_t i=0;i<fields.size();++i)
        for(size_t j=0;j<8;++j)out[16+i*8+j]=static_cast<std::uint8_t>(fields[i]>>(8*j));
    std::memcpy(out.data()+40,content_id,16);std::memcpy(out.data()+56,path.data(),path.size());
    return true;
}
inline bool Encode(std::string_view path,std::uint64_t package_size,std::uint64_t member_offset,
                   std::uint64_t logical_size,const void* content_id,bool block,Descriptor& out) {
    return Encode(path,package_size,member_offset,logical_size,content_id,block?Encoding::Indexed:Encoding::Raw,out);
}
}
