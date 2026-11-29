// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "nexus/original_game_index.hpp"

namespace nexus::game_index {
using linked_ncz::Byte;
using linked_ncz::Size;
using linked_ncz::Result;
using linked_ncz::Invalid;
using linked_ncz::NoMemory;

struct OriginalProof {
    original_index::Header header{};
    Size length{};
    bool decoded{};
    std::array<Size,8> position{};
    std::array<std::array<Byte,32>,8> samples{};
};

// For a solid stream, the tracer already reads the compressed member in order.
// Decode those same buffers and collect independent reference bytes for NX2.
// The normal verifier remains available for block layout or limited memory.
template<class Hash,class Ctr>
class SolidStreamProof {
    linked_ncz::detail::Header layout{};
    std::unique_ptr<linked_ncz::detail::Section[]> sections;
    std::unique_ptr<Byte[]> output;
    std::unique_ptr<ZSTD_DCtx,decltype(&ZSTD_freeDCtx)> decoder{nullptr,ZSTD_freeDCtx};
    OriginalProof& proof;
    Ctr& ctr;
    Hash hash;
    const Byte* expected;
    Size logical, written{}, section{};
    size_t frame_remaining{1};

    void Release() {
        decoder.reset();
        output.reset();
        sections.reset();
    }
    void Collect(const Byte* data,size_t count) {
        for (size_t i=0;i<proof.position.size();++i) {
            Size pos=proof.position[i];
            Size lo=std::max(written,pos), hi=std::min(written+count,pos+proof.samples[i].size());
            if (lo<hi) std::memcpy(proof.samples[i].data()+(lo-pos),data+(lo-written),hi-lo);
        }
        hash.Add(data,count);
        written+=count;
    }
public:
    SolidStreamProof(OriginalProof& p,Ctr& c,const Byte* digest,Size size)
        :proof(p),ctr(c),expected(digest),logical(size){}

    template<class Read>
    Result Start(Size stored,Read& read,Byte* scratch) {
        if (!expected) return 0;
        if (auto rc=linked_ncz::detail::ReadHeader(stored,logical,read,layout)) return rc;
        if (!layout.solid) return 0;
        sections.reset(new(std::nothrow) linked_ncz::detail::Section[layout.sections]);
        output.reset(new(std::nothrow) Byte[linked_ncz::Chunk]);
        decoder.reset(ZSTD_createDCtx());
        if (!sections || !output || !decoder) {Release();return 0;}
        if (auto rc=linked_ncz::detail::ZstdResult(ZSTD_DCtx_setParameter(decoder.get(),ZSTD_d_windowLogMax,27))) return rc;
        if (auto rc=linked_ncz::detail::ReadSections(layout,logical,read,sections.get(),scratch)) return rc;
        const Size last=logical-proof.samples[0].size();
        const Size first=std::min(linked_ncz::Prefix,last);
        proof.position={0,first,last};
        for (size_t i=3;i<proof.position.size();++i)
            proof.position[i]=first+linked_ncz::detail::le(expected+4*(i-3),8)%(last-first+1);
        return 0;
    }

    template<class Progress>
    Result Observe(Size offset,const Byte* data,size_t count,Progress& progress) {
        if (!decoder) return 0;
        if (offset<linked_ncz::Prefix)
            Collect(data,std::min<Size>(count,linked_ncz::Prefix-offset));
        const auto skip=static_cast<size_t>(offset<layout.payload ? std::min<Size>(count,layout.payload-offset) : 0);
        if (skip==count) return 0;
        ZSTD_inBuffer input{data+skip,count-skip,0};
        bool drain;
        do {
            const size_t before=input.pos;
            ZSTD_outBuffer out{output.get(),linked_ncz::Chunk,0};
            frame_remaining=ZSTD_decompressStream(decoder.get(),&out,&input);
            const Result rc=linked_ncz::detail::ZstdResult(frame_remaining);
            if (rc==NoMemory || rc==linked_ncz::WindowTooLarge) {Release();return 0;}
            if (rc) return rc;
            if (out.pos) {
                if (auto err=linked_ncz::detail::ApplySections(sections.get(),layout.sections,logical,
                        section,written,output.get(),out.pos,ctr)) return err;
                const Size before_write=written;
                Collect(output.get(),out.pos);
                // A single compressed USB read can expand into many MiB.
                // Poll cancellation while hashing, at each MiB of output.
                if ((before_write>>20)!=(written>>20))
                    if (auto err=progress()) return err;
            }
            if (input.pos<input.size && input.pos==before && !out.pos) return Invalid;
            drain=frame_remaining && out.pos==out.size;
        } while (input.pos<input.size || drain);
        return 0;
    }
    Result Finish() {
        if (!decoder) return 0;
        if (frame_remaining || written!=logical || std::memcmp(hash.Finish().data(),expected,32)) return Invalid;
        Release();
        proof.decoded=true;
        return 0;
    }
};

// Call only after the staged table checksum, flush and canonical reopen succeed.
template<class Preview>
Result VerifyBuilt(const OriginalProof& proof,const original_index::Header& published,Size file_length,Preview&& preview,
                   bool* mismatched=nullptr) {
    if(mismatched)*mismatched=false;
    if (!proof.decoded || published!=proof.header || file_length!=proof.length) return Invalid;
    std::array<Byte,32> sample{};
    for (size_t i=0;i<proof.position.size();++i) {
        if(auto rc=preview(proof.position[i],sample.data(),sample.size())) return rc;
        if(sample!=proof.samples[i]) {
            if(mismatched)*mismatched=true;
            return Invalid;
        }
    }
    return 0;
}
}
