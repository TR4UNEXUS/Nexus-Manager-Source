// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "nexus/linked_ncz_reader.hpp"
#include <type_traits>

namespace nexus::game_index_trace {
using linked_ncz::Byte;
using linked_ncz::Size;
using linked_ncz::Result;
using linked_ncz::Invalid;
using linked_ncz::NoMemory;
using linked_ncz::Prefix;
using linked_ncz::Chunk;
namespace detail {
using linked_ncz::detail::le;

class Sequences {
    ZSTD_DCtx* context;
    std::array<unsigned,3> rep{};
public:
    Sequences();
    ~Sequences();
    Sequences(const Sequences&)=delete;
    Sequences& operator=(const Sequences&)=delete;
    Result Reset();
    using Emit=Result(*)(void*,unsigned literals,unsigned match,unsigned distance);
    Result Decode(const Byte* data,size_t n,void* arg,Emit emit);
};

template<class Read,class Rows,class Progress>
class Tracer {
    Read& read;
    Rows& rows;
    Progress& progress;
    Size stored,logical,at{},limit{},pos=Prefix,frame_start{},window{};
    Size tree_at{},block_end{};
    unsigned tree_size{},kind{},huff{},literals{},used{};
    Size literal_at{};
    std::array<Byte,Chunk> buf;
    std::array<Byte,4096> cache;
    Size cached=UINT64_MAX,cache_size{};
    Sequences seq;

    Result Field(unsigned n,Size& v) {
        if (at>limit || n>limit-at || n>8) return Invalid;
        v=0;
        if(!n)return 0;
        // Coalesce short Zstd block header fields; payloads use USB directly.
        if(at<cached || at-cached>cache_size || n>cache_size-(at-cached)) {
            cached=at;
            // Avoid prefetching into the next I/O page: the compressed payload
            // immediately following this field may still start on this page.
            const Size within_page=cache.size()-(at%cache.size());
            cache_size=std::min<Size>(std::max<Size>(n,within_page),stored-at);
            if(auto rc=read(at,cache.data(),cache_size))return rc;
        }
        v=le(cache.data()+(at-cached),n);
        at+=n;
        return 0;
    }
    Result Emit(unsigned type,Size size,Size origin,unsigned id=0) {
        if(size>logical-pos)return Invalid;
        if(size) {
            if(auto rc=rows.Add(type,size,origin,id))return rc;
            pos+=size;
        }
        return 0;
    }
    Result Literal(unsigned n) {
        if(n>literals-used)return Invalid;
        if(auto rc=Emit(kind,n,literal_at+(kind==1?0:used),huff))return rc;
        used+=n;
        return 0;
    }
    static Result Sequence(void* p,unsigned ll,unsigned ml,unsigned distance) {
        auto& t=*static_cast<Tracer*>(p);
        if(ll>t.block_end-t.pos || ml>t.block_end-t.pos-ll)return Invalid;
        if(auto rc=t.Literal(ll))return rc;
        if(!distance || distance>t.pos-t.frame_start || distance>t.window)return Invalid;
        return t.Emit(3,ml,t.pos-distance);
    }
    Result Compressed(Size origin,unsigned n,Size max_block) {
        if(n<2)return Invalid;
        unsigned type=buf[0]&3,code=(buf[0]>>2)&3,lit_section{};
        huff=0;kind=type;used=0;
        if(type<2) {
            unsigned head=code==1?2:code==3?3:1;
            if(n<head)return Invalid;
            literals=le(buf.data(),head)>>(head==1?3:4);
            lit_section=head+(type==1?1:literals);
            literal_at=origin+head;
        } else {
            unsigned head=code<=1?3:code+2, bits=code<=1?10:code==2?14:18;
            if(n<head)return Invalid;
            Size field=le(buf.data(),head),mask=(Size{1}<<bits)-1;
            literals=(field>>4)&mask;
            unsigned encoded=(field>>(4+bits))&mask;
            if(!encoded || encoded>=n-head)return Invalid;
            unsigned tree_in_block=0;
            if(type==2) {
                unsigned d=buf[head];
                tree_in_block=d<128?d+1:1+(d-126)/2;
                if(tree_in_block>=encoded)return Invalid;
                tree_at=origin+head;
                tree_size=tree_in_block;
            }
            unsigned streams=code==0?1:4;
            if(!tree_size || (streams==4 && encoded-tree_in_block<10))return Invalid;
            if(auto rc=rows.Huff(tree_at,tree_size,streams,origin+head+tree_in_block,
                                 encoded-tree_in_block,literals,huff))return rc;
            kind=2;literal_at=0;lit_section=head+encoded;
        }
        if(lit_section>=n || literals>max_block)return Invalid;
        block_end=pos+std::min<Size>(max_block,logical-pos);
        if(auto rc=seq.Decode(buf.data()+lit_section,n-lit_section,this,Sequence))return rc;
        if(literals-used>block_end-pos)return Invalid;
        return Literal(literals-used);
    }
    Result Frame() {
        Size magic{},flags{},dict{},fcs{};
        if(auto rc=Field(4,magic))return rc;
        if((magic&~Size{15})==0x184D2A50) {
            Size skip{};
            if(auto rc=Field(4,skip))return rc;
            if(skip>limit-at)return Invalid;
            at+=skip;return 0;
        }
        if(magic!=0xfd2fb528)return Invalid;
        if(auto rc=Field(1,flags))return rc;
        if(flags&8)return Invalid;
        const bool single=flags&32;
        if(!single) {
            Size wd{};
            if(auto rc=Field(1,wd))return rc;
            const Size base=Size{1}<<(10+(wd>>3));
            window=base+(base>>3)*(wd&7);
        }
        const unsigned db=flags&3,fb=flags>>6;
        if(auto rc=Field(db==3?4:db,dict))return rc;
        if(dict)return Invalid;
        const unsigned fcs_bytes=fb?1u<<fb:single?1:0;
        if(auto rc=Field(fcs_bytes,fcs))return rc;
        if(fcs_bytes==2)fcs+=256;
        if(fcs_bytes && fcs>logical-pos)return Invalid;
        if(single)window=fcs;
        frame_start=pos;tree_size=0;
        if(auto rc=seq.Reset())return rc;
        const Size max_block=std::min<Size>(window,Chunk);
        Size word{};
        do {
            if(auto rc=Field(3,word))return rc;
            unsigned type=(word>>1)&3,n=word>>3;
            const unsigned packed=type==1?1:n;
            if(type==3 || n>max_block || packed>limit-at)return Invalid;
            const Size origin=at;
            at+=packed;
            if(type==2) {
                if(auto rc=read(origin,buf.data(),n))return rc;
                if(auto rc=Compressed(origin,n,max_block))return rc;
            } else if(auto rc=Emit(type,n,origin))return rc;
            if(auto rc=progress(pos,logical))return rc;
        } while(!(word&1));
        if(flags&4) {Size checksum{};if(auto rc=Field(4,checksum))return rc;}
        return !fcs_bytes || fcs==pos-frame_start?0:Invalid;
    }
public:
    Tracer(Size stored,Size logical,Read& read,Rows& rows,Progress& progress)
        :read(read),rows(rows),progress(progress),stored(stored),logical(logical) {}
    Result Run() {
        linked_ncz::detail::Header h{};
        if(auto rc=linked_ncz::detail::ReadHeader(stored,logical,read,h))return rc;
        at=h.payload;limit=stored;
        if(h.solid) {
            while(at<stored){if(auto rc=Frame())return rc;}
        } else {
            std::array<Byte,1024> sizes{};
            const Size block_size=Size{1}<<h.shift;
            for(unsigned i=0;i<h.block_count;) {
                const unsigned count=std::min<unsigned>(h.block_count-i,sizes.size()/4);
                if(auto rc=read(h.table+4*Size(i),sizes.data(),count*4))return rc;
                for(unsigned j=0;j<count;++j) {
                    const Size packed=le(sizes.data()+4*j,4),plain=std::min(block_size,logical-pos);
                    if(!packed || packed>plain || packed>stored-at)return Invalid;
                    limit=at+packed;
                    if(packed==plain) {
                        if(auto rc=Emit(0,plain,at))return rc;
                        at=limit;
                    } else {
                        const auto start=pos;
                        if(auto rc=Frame())return rc;
                        if(at!=limit || pos-start!=plain)return Invalid;
                    }
                    if(auto rc=progress(pos,logical))return rc;
                }
                i+=count;
            }
        }
        return at==stored && pos==logical?0:Invalid;
    }
};
}

// read() uses offsets relative to the start of this NCZ inside its package.
// Add and Huff emit locations in the original member; neither receives game bytes.
template<class Read,class Rows,class Progress>
Result Trace(Size stored,Size logical,Read&& read,Rows& rows,Progress&& progress) {
    using T=detail::Tracer<std::remove_reference_t<Read>,Rows,std::remove_reference_t<Progress>>;
    auto tracer=std::unique_ptr<T>(new(std::nothrow) T(stored,logical,read,rows,progress));
    return tracer?tracer->Run():NoMemory;
}
}
