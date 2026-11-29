// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "nexus/linked_ncz_reader.hpp"
#include <cstdio>
#include <string>

namespace nexus::original_index {
using linked_ncz::Byte;
using linked_ncz::Invalid;
using linked_ncz::NoMemory;
using linked_ncz::Prefix;
using linked_ncz::Result;
using linked_ncz::Size;
using linked_ncz::WindowTooLarge;
using Digest = std::array<Byte,32>;
using Header = std::array<Byte,160>;

inline std::string Path(const void* content, Size package, Size offset) {
    constexpr char digits[]="0123456789abcdef";
    std::string path="/nexus/game-index/v1/";
    const auto* id=static_cast<const Byte*>(content);
    for(unsigned i=0;i<16;++i){path+=digits[id[i]>>4];path+=digits[id[i]&15];}
    char suffix[48]{};
    std::snprintf(suffix,sizeof(suffix),"-%016llx-%016llx.nxi",
                  static_cast<unsigned long long>(package),static_cast<unsigned long long>(offset));
    return path+suffix;
}

inline bool Matches(const Header& h,Size file_size,Size stored,Size logical,const void* id,const Byte* expected) {
    using linked_ncz::detail::le;
    const Size version=le(h.data()+8,4);
    if(file_size<h.size() || std::memcmp(h.data(),"NXSLIDX1",8) || (version!=1 && version!=2) ||
        le(h.data()+12,4)!=h.size() || le(h.data()+16,8)!=stored || le(h.data()+24,8)!=logical ||
        !id || std::memcmp(h.data()+48,id,16) || std::memcmp(h.data()+64,id,16) ||
        (expected && std::memcmp(h.data()+64,expected,32)))return false;
    Size spans=le(h.data()+32,8), trees=le(h.data()+40,8), body=file_size-h.size();
    if(!spans || trees>body/32)return false;
    if(version==2) {
        // One directory entry per 256 spans, followed by variable-length pages.
        // The firmware checks page offsets and span coverage as it opens the route.
        const Size pages=1+(spans-1)/256, page_area=body-trees*32;
        return pages<=page_area/16 && page_area-pages*16>=pages;
    }
    if(spans>body/24)return false;
    Size rest=body-spans*24;
    return !(rest%32) && trees==rest/32;
}

// Authenticate the original compressed bytes, the NCA reconstructed sequentially and
// the index tables separately. Sample the on-demand reader against those original bytes.
// No game data is written. Calls stay scoped to the drive generation pinned by the caller.
template<class Hash,class Packed,class Index,class Preview,class Ctr,class Progress>
Result Verify(const Header& h,Size index_size,Size stored,Size logical,Packed&& packed,Index&& index,
              Preview&& preview,Ctr&& ctr,Progress&& progress,Digest& digest,bool* mismatched=nullptr) {
    if(mismatched)*mismatched=false;
    const auto mismatch=[&](){if(mismatched)*mismatched=true;return Invalid;};
    if(index_size<h.size() || logical<=Prefix || !stored)return Invalid;
    constexpr unsigned window=1024*1024;
    auto cache=std::unique_ptr<Byte[]>(new(std::nothrow) Byte[window]);
    if(!cache)return NoMemory;
    Hash table_hash,stored_hash,logical_hash;
    for(Size at=h.size();at<index_size;) {
        auto n=static_cast<size_t>(std::min<Size>(index_size-at,window));
        if(auto rc=index(at,cache.get(),n))return rc;
        table_hash.Add(cache.get(),n);at+=n;
    }
    if(std::memcmp(table_hash.Finish().data(),h.data()+128,32))return mismatch();
    Size start=UINT64_MAX,filled=0,hashed=0;
    const auto load=[&](Size at)->Result{
        Size base=at-at%window;
        if(base!=start) {
            filled=std::min<Size>(window,stored-base);
            if(auto rc=packed(base,cache.get(),static_cast<size_t>(filled)))return rc;
            start=base;
        }
        if(start==hashed) {stored_hash.Add(cache.get(),static_cast<size_t>(filled));hashed+=filled;}
        return 0;
    };
    const auto read=[&](Size at,void* out,size_t count)->Result{
        if(at>stored || count>stored-at)return Invalid;
        auto* target=static_cast<Byte*>(out);
        while(count) {
            if(auto rc=load(at))return rc;
            auto n=static_cast<size_t>(std::min<Size>(count,filled-(at-start)));
            std::memcpy(target,cache.get()+at-start,n);
            at+=n;target+=n;count-=n;
        }
        return 0;
    };
    constexpr unsigned sample_bytes=32;
    constexpr unsigned sample_count=8;
    const Size last=logical-sample_bytes, first_body=std::min(Prefix,last);
    std::array<Size,sample_count> positions{{0,first_body,last}};
    std::array<std::array<Byte,sample_bytes>,sample_count> samples{};
    for(unsigned i=3;i<sample_count;++i)
        positions[i]=first_body+(linked_ncz::detail::le(h.data()+64+4*(i-3),8)%(last-first_body+1));
    Size written=0;
    const auto output=[&](const void* data,size_t n)->Result{
        if(n>logical-written)return Invalid;
        const auto* bytes=static_cast<const Byte*>(data);
        for(unsigned i=0;i<sample_count;++i) {
            Size lo=std::max(written,positions[i]), hi=std::min(written+n,positions[i]+sample_bytes);
            if(hi>lo)std::memcpy(samples[i].data()+(lo-positions[i]),bytes+(lo-written),static_cast<size_t>(hi-lo));
        }
        logical_hash.Add(data,n);written+=n;return progress(written,logical);
    };
    const auto decode=linked_ncz::Decode(stored,logical,read,output,ctr);
    if(decode && decode!=WindowTooLarge && decode!=NoMemory)return decode;
    while(hashed<stored){if(auto rc=load(hashed))return rc;}
    if(std::memcmp(stored_hash.Finish().data(),h.data()+96,32))return mismatch();
    if(decode) {
        // A solid frame can require more history memory than the applet has.
        // Verify every mapped byte against the original NCA digest in that case.
        Hash mapped_hash;
        for(Size at=0;at<logical;) {
            const auto n=static_cast<size_t>(std::min<Size>(window,logical-at));
            if(auto rc=preview(at,cache.get(),n))return rc;
            mapped_hash.Add(cache.get(),n);at+=n;
            if(at>written){if(auto rc=progress(at,logical))return rc;}
        }
        digest=mapped_hash.Finish();
        return std::memcmp(digest.data(),h.data()+64,32)?mismatch():0;
    }
    digest=logical_hash.Finish();
    if(written!=logical || std::memcmp(digest.data(),h.data()+64,32))return mismatch();
    std::array<Byte,sample_bytes> sample{};
    for(unsigned i=0;i<sample_count;++i) {
        if(auto rc=preview(positions[i],sample.data(),sample.size()))return rc;
        if(sample!=samples[i])return mismatch();
    }
    return 0;
}
}
