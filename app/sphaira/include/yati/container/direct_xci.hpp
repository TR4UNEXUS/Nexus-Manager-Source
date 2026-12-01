#pragma once
#include "xci.hpp"
#include <algorithm>
#include <array>
#include <cstring>

namespace sphaira::yati::container {

inline u64 XciPadding(u64 size) { return (512-size%512)%512; }

// Construct a trimmed cartridge containing the playable secure partition.
// NCZ leaves the first NCA sector intact, so its HFS0 prefix hash can be
// computed before decompressing the rest of the member.
template<class Hash>
Result BuildDirectXci(source::Base& source, const Collections& stored, const Collections& expanded,
                      std::vector<u8>& header, s64& length, Hash hash) {
    constexpr size_t sector=512,root_at=0xf000;
    constexpr size_t max_table=32U<<20;
    if(stored.size()!=expanded.size() || expanded.empty() || expanded.size()>65536)return Result_XciInvalidHeader;
    Xci::Hfs0 secure{},root{};
    auto add=[&](Xci::Hfs0& h,const std::string& name,u64 offset,u64 size,const u8* first,size_t count) {
        Xci::Hfs0FileTableEntry entry{};
        entry.data_offset=offset;
        entry.data_size=size;
        entry.name_offset=h.header.string_table_size;
        entry.hash_size=count;
        hash(entry.hash,first,count);
        h.file_table.push_back(entry);
        h.string_table.push_back(name);
        h.header.string_table_size+=name.size()+1;
    };
    auto encode=[](Xci::Hfs0& h){
        h.header.magic=0x30534648;
        h.header.total_files=h.file_table.size();
        h.header.string_table_size+=XciPadding(h.GetHfs0Size());
        return h.GetHfs0Data();
    };
    u64 payload{};
    std::array<u8,sector> first{};
    for(size_t i=0;i<stored.size();++i){
        const auto& member=expanded[i];
        if(member.size<0 || member.name.empty() || member.name.size()>=max_table ||
           secure.GetHfs0Size()+sizeof(Xci::Hfs0FileTableEntry)+member.name.size()+sector>max_table)return Result_XciInvalidHeader;
        const size_t bytes=std::min<u64>(member.size,sector);
        if(stored[i].size<s64(bytes) || stored[i].offset<0)return Result_XciInvalidHeader;
        if(bytes)R_TRY(source.Read2(first.data(),stored[i].offset,bytes));
        const u64 aligned=u64(member.size)+XciPadding(member.size);
        if(aligned>u64(INT64_MAX)-payload)return Result_XciInvalidHeader;
        add(secure,member.name,payload,member.size,first.data(),bytes);
        payload+=aligned;
    }
    auto inner=encode(secure);
    if(payload>u64(INT64_MAX)-inner.size()-root_at-sector)return Result_XciInvalidHeader;
    add(root,"secure",0,inner.size()+payload,inner.data(),sector);
    auto outer=encode(root);
    header.assign(root_at+outer.size()+inner.size(),0);
    length=header.size()+payload;
    for(s64 start:{0,0x1000}){
        R_TRY(source.Read2(header.data(),start,sector));
        if(!std::memcmp(header.data()+0x100,"HEAD",4))break;
        std::fill_n(header.data(),sector,0);
    }
    std::memcpy(header.data()+0x100,"HEAD",4);
    const auto field=[&](size_t offset,auto value){std::memcpy(header.data()+offset,&value,sizeof(value));};
    field(0x104,u32((root_at+outer.size())/sector));
    field(0x118,u64(length/sector-1));
    field(0x130,u64(root_at));
    field(0x138,u64(outer.size()));
    hash(header.data()+0x140,outer.data(),outer.size());
    std::memcpy(header.data()+root_at,outer.data(),outer.size());
    std::memcpy(header.data()+root_at+outer.size(),inner.data(),inner.size());
    return 0;
}

}

