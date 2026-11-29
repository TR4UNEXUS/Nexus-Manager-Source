// SPDX-License-Identifier: GPL-3.0-or-later
#include "nexus/game_index_trace.hpp"
#include <bit>

// Use exactly the Zstd implementation with which Manager decodes the same NCZ.
// These pinned v1.5.7 internal tables are isolated from all other translation units.
#undef ZSTD_STATIC_LINKING_ONLY
extern "C" {
#include <decompress/zstd_decompress_internal.h>
}
static_assert(ZSTD_VERSION_NUMBER==10507,"Review the sequence table bridge when updating Zstd");

namespace nexus::game_index_trace::detail {
namespace {
class ReverseBits {
    const Byte* bytes;
    unsigned size,position{};
    bool valid;
public:
    ReverseBits(const Byte* src,unsigned n) : bytes(src),size(n),valid(n && src[n-1]) {
        if(valid)position=(n-1)*8+std::bit_width(static_cast<unsigned>(src[n-1]))-1;
    }
    unsigned Take(unsigned n) {
        if(n>position || n>31) {valid=false;return 0;}
        if(!n)return 0;
        position-=n;
        const unsigned offset=position/8;
        // Keep large tables of tiny FSE states cheap to traverse on ARM.
        Size word{};
        if(size-offset>=8 && std::endian::native==std::endian::little)
            std::memcpy(&word,bytes+offset,8);
        else word=le(bytes+offset,std::min<unsigned>(8,size-offset));
        return (word>>(position&7))&((Size{1}<<n)-1);
    }
    bool Good() const {return valid;}
    bool Done() const {return valid && !position;}
};

unsigned TableLog(const ZSTD_seqSymbol* table) {
    ZSTD_seqSymbol_header header{};
    static_assert(sizeof(header)==sizeof(*table));
    std::memcpy(&header,table,sizeof(header));
    return header.tableLog;
}
}
Sequences::Sequences() : context(ZSTD_createDCtx()) {}
Sequences::~Sequences(){ZSTD_freeDCtx(context);}
Result Sequences::Reset() {
    if(!context)return NoMemory;
    if(ZSTD_isError(ZSTD_decompressBegin(context)))return Invalid;
    rep={1,4,8};
    return 0;
}
Result Sequences::Decode(const Byte* data,size_t n,void* arg,Emit emit) {
    if(!context || !n || n>Chunk)return Invalid;
    int count{};
    const size_t h=ZSTD_decodeSeqHeaders(context,&count,data,n);
    if(ZSTD_isError(h) || h>n || count<0 || count>static_cast<int>(Chunk/3))return Invalid;
    if(!count)return h==n?0:Invalid;
    context->fseEntropy=1;
    const auto *ll=context->LLTptr,*of=context->OFTptr,*ml=context->MLTptr;
    if(!ll || !of || !ml)return Invalid;
    const auto ll_log=TableLog(ll),of_log=TableLog(of),ml_log=TableLog(ml);
    if(ll_log>9 || of_log>8 || ml_log>9)return Invalid;
    ReverseBits bits(data+h,static_cast<unsigned>(n-h));
    unsigned ls=bits.Take(ll_log),os=bits.Take(of_log),ms=bits.Take(ml_log);
    for(int i=0;i<count;++i) {
        if(!bits.Good() || ls>=(1u<<ll_log) || os>=(1u<<of_log) || ms>=(1u<<ml_log))return Invalid;
        const auto l=ll[1+ls],o=of[1+os],m=ml[1+ms];
        unsigned distance;
        if(o.nbAdditionalBits>1) {
            distance=o.baseValue+bits.Take(o.nbAdditionalBits);
            rep[2]=rep[1];rep[1]=rep[0];rep[0]=distance;
        } else if(!o.nbAdditionalBits) {
            distance=rep[l.baseValue==0?1:0];
            if(!l.baseValue)rep[1]=rep[0];
            rep[0]=distance;
        } else {
            const unsigned which=o.baseValue+(l.baseValue==0)+bits.Take(1);
            if(!which || which>3)return Invalid;
            distance=which==3?rep[0]-1:rep[which];
            if(which!=1)rep[2]=rep[1];
            rep[1]=rep[0];rep[0]=distance;
        }
        const unsigned length=m.baseValue+bits.Take(m.nbAdditionalBits);
        const unsigned literals=l.baseValue+bits.Take(l.nbAdditionalBits);
        if(!bits.Good() || !distance || length<3)return Invalid;
        if(auto rc=emit(arg,literals,length,distance))return rc;
        if(i+1<count) {
            ls=l.nextState+bits.Take(l.nbBits);
            ms=m.nextState+bits.Take(m.nbBits);
            os=o.nextState+bits.Take(o.nbBits);
        }
    }
    return bits.Done()?0:Invalid;
}
}
