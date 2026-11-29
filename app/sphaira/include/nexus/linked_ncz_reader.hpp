// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <memory>
#include <new>
#include <zstd.h>
#include <zstd_errors.h>

namespace nexus::linked_ncz {
using Result = std::uint32_t;
using Size = std::uint64_t;
using Byte = std::uint8_t;
inline constexpr Result Invalid = (11u << 9) | 345u;
inline constexpr Result NoMemory = (2u << 9) | 345u;
inline constexpr Result WindowTooLarge = (921u << 9) | 505u;
inline constexpr Size Prefix = 0x4000;
inline constexpr unsigned Chunk = 128 * 1024;
enum class Layout { Direct, Prepare };

namespace detail {
inline Size le(const Byte* p, unsigned n) {
    Size v{};
    for (unsigned i = 0; i < n; ++i) v |= Size(p[i]) << (8*i);
    return v;
}

struct Section {
    Size start, end;
    unsigned mode;
    std::array<Byte,16> key, nonce;
};
struct Header {
    Size sections{}, payload{}, table{};
    std::uint32_t block_count{};
    unsigned shift{};
    bool solid{};
};

template<class Read>
Result ReadHeader(Size stored, Size logical, Read& read, Header& h) {
    if (logical <= Prefix || stored < Prefix+16+64+8) return Invalid;
    std::array<Byte,24> b{};
    if (auto rc = read(Prefix,b.data(),16)) return rc;
    if (std::memcmp(b.data(),"NCZSECTN",8)) return Invalid;
    h.sections=le(b.data()+8,8);
    if (!h.sections || h.sections>262144 || h.sections>(stored-Prefix-16-8)/64) return Invalid;
    const Size after_sections=Prefix+16+64*h.sections;
    if (auto rc=read(after_sections,b.data(),8)) return rc;
    if (std::memcmp(b.data(),"NCZBLOCK",8)) {
        if (le(b.data(),4)!=0xFD2FB528) return Invalid;
        h.solid=true;
        h.payload=after_sections;
        return 0;
    }
    if (stored-after_sections<24) return Invalid;
    if (auto rc=read(after_sections+8,b.data()+8,16)) return rc;
    h.shift=b[11];
    if (b[8]!=2 || b[9]!=1 || b[10] || h.shift<14 || h.shift>32) return Invalid;
    h.block_count=static_cast<std::uint32_t>(le(b.data()+12,4));
    const Size body=logical-Prefix, cap=Size{1}<<h.shift;
    h.table=after_sections+24;
    if (le(b.data()+16,8)!=body || !h.block_count || h.block_count>(1u<<22) ||
        h.block_count!=(body-1)/cap+1 || h.block_count>(stored-h.table)/4) return Invalid;
    h.payload=h.table+4*Size(h.block_count);
    return 0;
}

template<class Read>
Result ReadSections(const Header& h, Size logical, Read& read, Section* sections, Byte* scratch) {
    Size last=0;
    for (Size i=0;i<h.sections;) {
        const unsigned count=static_cast<unsigned>(std::min<Size>(Chunk/64,h.sections-i));
        if (auto rc=read(Prefix+16+i*64,scratch,count*64)) return rc;
        for (unsigned j=0;j<count;++j) {
            const auto* b=scratch+64*j;
            auto& s=sections[i+j];
            s.start=le(b,8);
            const Size len=le(b+8,8), mode=le(b+16,8);
            if (s.start<last || s.start>logical || len>logical-s.start ||
                (!len && (i+j+1!=h.sections || s.start!=last)) ||
                (mode!=0 && mode!=1 && mode!=3 && mode!=4)) return Invalid;
            s.end=s.start+len; s.mode=static_cast<unsigned>(mode);
            std::memcpy(s.key.data(),b+32,16);
            std::memcpy(s.nonce.data(),b+48,16);
            last=s.end;
        }
        i+=count;
    }
    return 0;
}

template<class Ctr>
Result ApplySections(const Section* sections, Size count, Size logical, Size& section,
                     Size pos, Byte* data, size_t n, Ctr& ctr) {
    if (n>logical-pos) return Invalid;
    for (size_t off=0;off<n;) {
        const Size at=pos+off;
        while (section<count && sections[section].end<=at) ++section;
        if (section==count) break;
        const auto& s=sections[section];
        if (at<s.start) {
            off+=static_cast<size_t>(std::min<Size>(n-off,s.start-at));
            continue;
        }
        const auto bytes=static_cast<size_t>(std::min<Size>(n-off,s.end-at));
        if (s.mode==3 || s.mode==4)
            if (auto rc=ctr(data+off,bytes,s.key.data(),s.nonce.data(),at)) return rc;
        off+=bytes;
    }
    return 0;
}

inline Result ZstdResult(size_t rc) {
    if (!ZSTD_isError(rc)) return 0;
    switch (ZSTD_getErrorCode(rc)) {
    case ZSTD_error_memory_allocation: return NoMemory;
    case ZSTD_error_frameParameter_windowTooLarge: return WindowTooLarge;
    default: return Invalid;
    }
}
}

// Read is relative to the NCZ member, never the USB volume or the containing NSP.
template<class Read>
Result Inspect(Size stored, Size logical, Read&& read, Layout& layout) {
    detail::Header h;
    if (auto rc=detail::ReadHeader(stored,logical,read,h)) return rc;
    layout=(!h.solid && h.shift<=20 && h.sections<=64 && h.block_count<=(1u<<20))?
        Layout::Direct:Layout::Prepare;
    return 0;
}

// Stream the original NCA once. The sink handles integrity verification and publishes
// only a completed member. No plaintext, decryption keys or scratch cache are serialized.
template<class Read,class Write,class Ctr>
Result Decode(Size stored, Size logical, Read&& read, Write&& write, Ctr&& ctr) {
    detail::Header h;
    if (auto rc=detail::ReadHeader(stored,logical,read,h)) return rc;
    auto sections=std::unique_ptr<detail::Section[]>(new(std::nothrow) detail::Section[h.sections]);
    std::unique_ptr<Byte[]> in(new(std::nothrow) Byte[Chunk]), out(new(std::nothrow) Byte[Chunk]);
    if (!sections || !in || !out) return NoMemory;
    if (auto rc=detail::ReadSections(h,logical,read,sections.get(),in.get())) return rc;
    std::unique_ptr<ZSTD_DCtx,decltype(&ZSTD_freeDCtx)> decoder(ZSTD_createDCtx(),ZSTD_freeDCtx);
    if (!decoder) return NoMemory;
    // Solid NSZ files can declare a 128 MiB history window. This memory is used
    // only during preparation in the application, never inside the firmware.
    if (auto rc=detail::ZstdResult(ZSTD_DCtx_setParameter(decoder.get(),ZSTD_d_windowLogMax,27))) return rc;
    if (auto rc=read(0,in.get(),static_cast<size_t>(Prefix))) return rc;
    if (auto rc=write(in.get(),static_cast<size_t>(Prefix))) return rc;
    Size pos=Prefix, section=0;
    const auto emit=[&](Byte* data,size_t n)->Result {
        if (auto rc=detail::ApplySections(sections.get(),h.sections,logical,section,pos,data,n,ctr)) return rc;
        if (auto rc=write(data,n)) return rc;
        pos+=n;
        return 0;
    };
    Size cursor=h.payload;
    const auto pump=[&](Size packed,Size plain,bool raw,bool single_frame)->Result {
        if (!packed || cursor>stored || packed>stored-cursor || plain>logical-pos) return Invalid;
        const Size end=cursor+packed, goal=pos+plain;
        size_t remaining=1;
        if (!raw) {
            if (auto rc=detail::ZstdResult(ZSTD_DCtx_reset(decoder.get(),ZSTD_reset_session_only))) return rc;
        }
        while (cursor<end) {
            const auto n=static_cast<size_t>(std::min<Size>(end-cursor,Chunk));
            if (auto rc=read(cursor,in.get(),n)) return rc;
            cursor+=n;
            if (raw) {
                if (auto rc=emit(in.get(),n)) return rc;
                continue;
            }
            ZSTD_inBuffer input{in.get(),n,0};
            bool drain=false;
            do {
                const auto before=input.pos;
                ZSTD_outBuffer output{out.get(),Chunk,0};
                remaining=ZSTD_decompressStream(decoder.get(),&output,&input);
                if (auto rc=detail::ZstdResult(remaining)) return rc;
                if (output.pos>goal-pos) return Invalid;
                if (output.pos) {
                    if (auto rc=emit(out.get(),output.pos)) return rc;
                }
                if (!remaining && single_frame && (input.pos!=n || cursor!=end)) return Invalid;
                if (!output.pos && before==input.pos && input.pos<n) return Invalid;
                drain=remaining && output.pos==output.size;
            } while (input.pos<n || drain);
        }
        return pos==goal && (raw || !remaining) ? 0 : Invalid;
    };
    if (h.solid) return pump(stored-cursor,logical-pos,false,false);
    const Size cap=Size{1}<<h.shift;
    std::array<Byte,1024> lengths{};
    for (std::uint32_t i=0;i<h.block_count;) {
        const auto count=std::min<std::uint32_t>(h.block_count-i,lengths.size()/4);
        if (auto rc=read(h.table+4*Size(i),lengths.data(),4*count)) return rc;
        for (std::uint32_t j=0;j<count;++j) {
            const auto n=detail::le(lengths.data()+4*j,4);
            const Size plain=std::min(cap,logical-pos);
            if (!n || n>plain) return Invalid;
            if (auto rc=pump(n,plain,n==plain,true)) return rc;
        }
        i+=count;
    }
    return cursor==stored && pos==logical ? 0 : Invalid;
}
}
