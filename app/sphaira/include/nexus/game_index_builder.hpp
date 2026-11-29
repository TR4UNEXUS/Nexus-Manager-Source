// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "nexus/original_game_index.hpp"
#include "nexus/game_index_trace.hpp"
#include "nexus/game_index_rows.hpp"
#include "nexus/game_index_stream_proof.hpp"
#include <type_traits>

namespace nexus::game_index {
using linked_ncz::Byte;
using linked_ncz::Size;
using linked_ncz::Result;
using linked_ncz::Invalid;
using linked_ncz::NoMemory;

namespace builder_detail {
inline constexpr std::size_t BufferSize = 512*1024;
inline constexpr Size ProgressTotal = 1000000;
inline void Put(Byte* dst,Size v,unsigned bytes) {
    for(unsigned i=0;i<bytes;++i){dst[i]=static_cast<Byte>(v);v>>=8;}
}
inline Size Scale(Size done,Size total,Size weight) {
    return done>=total ? weight : static_cast<Size>(double(done)/double(total)*double(weight));
}

// The tracer seeks past raw literals and can revisit a block-size table.
// Hash every compressed byte in original order while filling the read cache.
// Small frame-header reads and skipped payloads share one USB pass.
template<class Hash,class Reader,class Progress,class Observer>
class Source {
    Size length,hashed{},start{UINT64_MAX};
    std::size_t filled{};
    Reader& reader;
    Progress& progress;
    Observer& observer;
    Byte* buffer;
    Hash sha;
    Result Load(Size offset) {
        auto n=static_cast<std::size_t>(std::min<Size>(BufferSize,length-offset));
        if(auto rc=reader(offset,buffer,n))return rc;
        start=offset;filled=n;
        if(start==hashed) {
            if(auto rc=observer.Observe(start,buffer,n,progress))return rc;
            sha.Add(buffer,n); hashed+=n;
        }
        return 0;
    }
public:
    Source(Size len,Reader& r,Progress& p,Observer& o,Byte* b):length(len),reader(r),progress(p),observer(o),buffer(b){}
    Result Read(Size at,void* data,std::size_t n) {
        if(at>length || n>length-at || (n&&!data))return Invalid;
        auto* dst=static_cast<Byte*>(data);
        while(n) {
            Size base=at-at%BufferSize;
            while(hashed<base) {
                if(auto rc=Load(hashed))return rc;
                if(auto rc=progress())return rc;
            }
            if(base!=start){if(auto rc=Load(base))return rc;}
            auto amount=std::min<std::size_t>(n,filled-static_cast<std::size_t>(at-start));
            std::memcpy(dst,buffer+(at-start),amount);
            n-=amount;at+=amount;dst+=amount;
        }
        return 0;
    }
    Result Complete(original_index::Digest& digest) {
        while(hashed<length) {
            if(auto rc=Load(hashed))return rc;
            if(auto rc=progress())return rc;
        }
        digest=sha.Finish();return 0;
    }
};
}

// Io owns four private temporary metadata streams (0..3) and a separate
// temporary .nxi on USB (4). The caller syncs/checks the completed work
// before publishing the .nxi under the name used by NX2.
template<class Hash,class Reader,class Io,class Progress,class Ctr>
Result Build(Size stored,Size logical,const void* id,const Byte* expected,Reader&& reader,
             Io& io,Progress&& progress,OriginalProof& proof,Ctr&& ctr,bool title_mode=false) {
    using namespace builder_detail;
    proof={};
    if(!id || stored<=linked_ncz::Prefix || logical<=linked_ncz::Prefix || logical>INT64_MAX ||
       stored>INT64_MAX || (expected&&std::memcmp(expected,id,16)))return Invalid;
    auto temp=std::unique_ptr<Byte[]>(new(std::nothrow) Byte[BufferSize]);
    if(!temp)return NoMemory;
    Size shown=0;
    const auto tick=[&]()->Result{return progress(shown,ProgressTotal);};
    if(auto rc=tick())return rc;
    SolidStreamProof<Hash,std::remove_reference_t<Ctr>> verifier(proof,ctr,expected,logical);
    if(auto rc=verifier.Start(stored,reader,temp.get()))return rc;
    Source<Hash,std::remove_reference_t<Reader>,decltype(tick),decltype(verifier)> source(stored,reader,tick,verifier,temp.get());
    auto read=[&](Size at,void* out,std::size_t n)->Result{return source.Read(at,out,n);};
    original_index::Digest decoded{},packed{};
    const Size start_trace=expected?0:200000;
    if(expected)std::memcpy(decoded.data(),expected,decoded.size());
    else {
        // Metadata may have only its truncated SHA in the original filename.
        // Stream its full digest without writing a plaintext file.
        Hash logical_hash;
        Size position=0;
        auto consume=[&](const void* data,std::size_t n)->Result{
            if(n>logical-position)return Invalid;
            logical_hash.Add(data,n);position+=n;shown=Scale(position,logical,start_trace);
            return tick();
        };
        if(auto rc=linked_ncz::Decode(stored,logical,read,consume,ctr))return rc;
        decoded=logical_hash.Finish();
        if(position!=logical || std::memcmp(decoded.data(),id,16))return Invalid;
    }
    Rows<Io> rows(io,logical,true,title_mode);
    auto tracing=[&](Size pos,Size end)->Result {
        if(end!=logical || pos>end)return Invalid;
        shown=start_trace+Scale(pos,end,750000-start_trace);return tick();
    };
    if(auto rc=game_index_trace::Trace(stored,logical,read,rows,tracing))return rc;
    if(auto rc=rows.Finish())return rc;
    if(auto rc=source.Complete(packed))return rc;
    if(auto rc=verifier.Finish())return rc;

    // Emit sized pages only after the directory length is known. Coalesce
    // rows into USB writes. No NCA payload or key is put in the output.
    const Size body=rows.BodyBytes();
    if(!rows.SpanCount() || !body || body>INT64_MAX-proof.header.size())return Invalid;
    Hash table_hash;
    Size written=0;
    std::size_t buffered=0;
    auto flush=[&]()->Result {
        if(buffered){
            if(auto rc=io.Write(4,proof.header.size()+written,temp.get(),buffered))return rc;
            written+=buffered;buffered=0;
        }
        shown=750000+Scale(written,body,250000);return tick();
    };
    // Reserve the header area for USB APIs that only allow writes up to EOF.
    if(auto rc=io.Write(4,0,proof.header.data(),proof.header.size()))return rc;
    auto append=[&](const void* data,std::size_t n)->Result {
        if(buffered>body-written || n>body-written-buffered)return Invalid;
        const auto* p=static_cast<const Byte*>(data);
        table_hash.Add(p,n);
        while(n) {
            auto amount=std::min(n,BufferSize-buffered);
            std::memcpy(temp.get()+buffered,p,amount);buffered+=amount;p+=amount;n-=amount;
            if(buffered==BufferSize){if(auto rc=flush())return rc;}
        }
        return 0;
    };
    if(auto rc=rows.EmitBody(append))return rc;
    if(auto rc=flush())return rc;
    if(written!=body)return Invalid;
    auto* h=proof.header.data();
    std::memcpy(h,"NXSLIDX1",8);
    Put(h+8,2,4);Put(h+12,proof.header.size(),4);
    Put(h+16,stored,8);Put(h+24,logical,8);Put(h+32,rows.SpanCount(),8);Put(h+40,rows.HuffCount(),8);
    std::memcpy(h+48,id,16);std::memcpy(h+64,decoded.data(),32);
    std::memcpy(h+96,packed.data(),32);std::memcpy(h+128,table_hash.Finish().data(),32);
    if(auto rc=io.Write(4,0,h,proof.header.size()))return rc;
    proof.length=proof.header.size()+body;
    return 0;
}

template<class Hash,class Io,class Progress>
Result CheckStaged(Io& io,const OriginalProof& proof,Progress&& progress) {
    using namespace builder_detail;
    original_index::Header h;
    if(proof.length<=h.size())return Invalid;
    if(auto rc=io.Read(4,0,h.data(),h.size()))return rc;
    if(h!=proof.header)return Invalid;
    auto tmp=std::unique_ptr<Byte[]>(new(std::nothrow) Byte[BufferSize]);
    if(!tmp)return NoMemory;
    Hash body;
    for(Size at=h.size();at<proof.length;) {
        if(auto rc=progress(Scale(at,proof.length,ProgressTotal),ProgressTotal))return rc;
        const auto n=static_cast<std::size_t>(std::min<Size>(BufferSize,proof.length-at));
        if(auto rc=io.Read(4,at,tmp.get(),n))return rc;
        body.Add(tmp.get(),n);at+=n;
    }
    if(std::memcmp(body.Finish().data(),h.data()+128,32))return Invalid;
    return progress(ProgressTotal,ProgressTotal);
}
}
