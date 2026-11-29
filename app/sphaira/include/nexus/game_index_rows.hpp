// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <new>

// Bounded-memory producer for the same NXSLIDX1/v2 pages as the PC indexer.
// Io supplies Result Read/Write(file, byte_offset, buffer, length) on four
// private scratch files. They hold integer references to the original NCZ.
namespace nexus::game_index {
using Result=std::uint32_t;
using Size=std::uint64_t;
using Byte=std::uint8_t;
namespace row_detail {
inline constexpr Result Invalid=(11u<<9)|345u;
inline constexpr unsigned Block=256, Chunk=64*1024, Sector=4096, Dir=0, Pages=1, Huffman=2, Depths=3;
inline Size Load(const Byte *p,unsigned n) {
    Size x=0;for(unsigned i=0;i<n;++i)x|=Size(p[i])<<(8*i);return x;
}
inline void Store(Byte *p,unsigned n,Size x) {
    for(unsigned i=0;i<n;++i){p[i]=Byte(x);x>>=8;}
}
inline bool Fits(Size at,Size n,Size end){return at<=end && n<=end-at;}
inline Size Zig(Size from,Size to){return from>to ? (from-to)*2-1 : (to-from)*2;}
inline bool Unzig(Size &from,Size zig) {
    Size d=zig>>1;
    if(zig&1) { if(d>=from)return false;from-=d+1; }
    else { if(d>UINT64_MAX-from)return false;from+=d; }
    return true;
}
struct Entry {Size start{},end{},origin{};unsigned huff{};Byte kind{},depth{};};
struct HistoryPage {Size number{UINT64_MAX};std::array<Entry,Block> entries;};

// We append metadata and occasionally seek backwards to resolve matches.
// Reads of the unflushed tail are served directly from the append buffer.
struct Temp {
    Size committed{}, length{};
    std::array<Byte,Chunk> tail;
    unsigned warm_size{};
    std::unique_ptr<Byte[]> warm;
    bool Warm(unsigned size) {
        warm.reset(new(std::nothrow) Byte[size]);
        warm_size=warm?size:0;
        return warm_size!=0;
    }
    void Cool() { warm.reset();warm_size=0; }
    struct ReadPage {Size sector{UINT64_MAX};std::array<Byte,Sector> bytes;};
    std::array<ReadPage,8> hot;
    template<class Io> Result Flush(Io &io,unsigned file){
        if(length==committed)return 0;
        const auto n=std::size_t(length-committed);
        if(auto rc=io.Write(file,committed,tail.data(),n))return rc;
        // Flush is called at a full Chunk boundary, so this copy never
        // straddles the end of the ring. Source data remains in the temp file.
        if(warm)std::memcpy(warm.get()+(committed%warm_size),tail.data(),n);
        committed=length;
        return 0;
    }
    template<class Io> Result Append(Io &io,unsigned file,const void *input,std::size_t n){
        if(!Fits(length,n,INT64_MAX))return Invalid;
        auto *in=static_cast<const Byte*>(input);
        while(n) {
            const auto occupied=std::size_t(length-committed),take=std::min(n,Chunk-occupied);
            std::memcpy(tail.data()+occupied,in,take);
            length+=take;in+=take;n-=take;
            if(length-committed==Chunk)if(auto rc=Flush(io,file))return rc;
        }
        return 0;
    }
    template<class Io> Result Read(Io &io,unsigned file,Size at,void *output,std::size_t n){
        if(!Fits(at,n,length))return Invalid;
        auto *out=static_cast<Byte*>(output);
        while(n && at<committed) {
            const Size oldest=committed-std::min<Size>(warm_size,committed);
            if(warm && at>=oldest){
                const auto slot=static_cast<unsigned>(at%warm_size);
                const auto take=std::size_t(std::min<Size>({n,warm_size-slot,committed-at}));
                std::memcpy(out,warm.get()+slot,take);
                n-=take;at+=take;out+=take;
                continue;
            }
            if(n>=Sector*2) {
                const auto take=std::size_t(std::min<Size>(n,oldest-at));
                if(auto rc=io.Read(file,at,out,take))return rc;
                at+=take;out+=take;n-=take;
                continue;
            }
            const auto sector=at/Sector,base=sector*Sector;
            auto &page=hot[sector%hot.size()];
            if(page.sector!=sector) {
                page.sector=UINT64_MAX;
                if(auto rc=io.Read(file,base,page.bytes.data(),std::size_t(std::min<Size>(Sector,committed-base))))return rc;
                page.sector=sector;
            }
            const auto take=std::size_t(std::min<Size>({n,Sector-(at-base),committed-at}));
            std::memcpy(out,page.bytes.data()+(at-base),take);
            at+=take;out+=take;n-=take;
        }
        if(n)std::memcpy(out,tail.data()+std::size_t(at-committed),n);
        return 0;
    }
};
struct Work {
    std::array<Temp,4> files;
    std::array<Entry,Block> active;
    std::array<HistoryPage,64> history;
    struct DirectoryEntry {Size end,offset;};
    std::array<DirectoryEntry,8192> directory;
    // A slot identifies the page containing this 4 KiB logical boundary.
    // Lookups validate the covered window before using a wrapped slot.
    static constexpr unsigned BucketShift=12;
    std::array<Size,16384> boundary_page;
    std::array<Byte,Block*30> encoding,decoding;
    std::array<Byte,Block/2+1> depths;
    std::array<Byte,Chunk> transfer;
};
inline bool Var(const Byte *&p,const Byte *end,Size &value) {
    value=0;
    for(unsigned shift=0;shift<64 && p!=end;shift+=7) {
        const unsigned b=*p++;
        if(shift==63 && b>1)return false;
        value|=Size(b&127)<<shift;
        if(!(b&128))return shift==0 || b!=0;
    }
    return false;
}
}

template<class Io> class Rows {
    using Entry=row_detail::Entry;
    using Work=row_detail::Work;
    static constexpr unsigned Block=row_detail::Block, MaxDepth=3;
    static constexpr Result Invalid=row_detail::Invalid, NoMemory=(2u<<9)|345u;
    static constexpr Size Prefix=0x4000, HeaderSize=160;
    Io &io;
    Size logical,position{Prefix},spans{},trees{},pages{},active_start{Prefix},last_page{UINT64_MAX};
    std::unique_ptr<Work> buf;
    Entry pending{};
    unsigned active_rows{},encoded{};
    Size previous_source{},previous_huff{};
    bool finished{};
    Result Append(unsigned f,const void *p,std::size_t n) {return buf->files[f].Append(io,f,p,n);}
    Result Read(unsigned f,Size at,void *p,std::size_t n) {return buf->files[f].Read(io,f,at,p,n);}
    Result Directory(Size page,Size &end,Size &start) {
        Byte b[16];
        if(page>=pages)return Invalid;
        if(pages-page<=buf->directory.size()){
            const auto &entry=buf->directory[page%buf->directory.size()];
            end=entry.end;start=entry.offset;return 0;
        }
        if(auto rc=Read(row_detail::Dir,page*16,b,16))return rc;
        end=row_detail::Load(b,8);start=row_detail::Load(b+8,8);
        return 0;
    }
    Result FindPage(Size at,Size &number) {
        if(at>=active_start){number=pages;return 0;}
        if(last_page!=UINT64_MAX){
            auto &hot=buf->history[last_page%buf->history.size()];
            if(hot.number==last_page && at>=hot.entries.front().start && at<hot.entries.back().end){number=last_page;return 0;}
        }
        Size lo=0,hi=pages;
        constexpr unsigned shift=Work::BucketShift;
        const Size bucket=at>>shift,last=(active_start-1)>>shift;
        if(last-bucket<buf->boundary_page.size()) {
            lo=buf->boundary_page[bucket%buf->boundary_page.size()];
            if(bucket<last)hi=buf->boundary_page[(bucket+1)%buf->boundary_page.size()]+1;
            if(lo+1==hi){number=lo;return 0;}
        }
        while(lo<hi) {
            const Size m=lo+(hi-lo)/2;
            Size end{},start{};
            if(auto rc=Directory(m,end,start))return rc;
            if(end>at)hi=m;else lo=m+1;
        }
        number=lo;return lo<pages?0:Invalid;
    }
    Result Page(Size num,const Entry *&out,unsigned &count) {
        if(num==pages){out=buf->active.data();count=active_rows;return 0;}
        auto &hit=buf->history[num%buf->history.size()];
        count=Block;out=hit.entries.data();last_page=num;
        if(hit.number==num)return 0;
        hit.number=UINT64_MAX;
        Size end{},offset{},begin=Prefix,next=buf->files[row_detail::Pages].length,unused{};
        if(auto rc=Directory(num,end,offset))return rc;
        if(num)if(auto rc=Directory(num-1,begin,unused))return rc;
        if(num+1<pages)if(auto rc=Directory(num+1,unused,next))return rc;
        if(next<=offset || next-offset>buf->decoding.size() || begin>=end)return Invalid;
        if(auto rc=Read(row_detail::Pages,offset,buf->decoding.data(),std::size_t(next-offset)))return rc;
        if(auto rc=Read(row_detail::Depths,num*buf->depths.size(),buf->depths.data(),buf->depths.size()))return rc;
        const Byte *p=buf->decoding.data(),*stop=p+(next-offset);
        Size source=0,tree=0;
        for(unsigned i=0;i<Block;++i) {
            Size tag{},arg{},h{};
            if(!row_detail::Var(p,stop,tag)||!row_detail::Var(p,stop,arg))return Invalid;
            const Byte kind=Byte(tag&3);const Size length=(tag>>2)+1;
            if(!row_detail::Fits(begin,length,end))return Invalid;
            if(kind<2){if(!row_detail::Unzig(source,arg))return Invalid;arg=source;}
            else if(kind==2){
                if(!row_detail::Var(p,stop,h)||!row_detail::Unzig(tree,h)||tree>=trees)return Invalid;
                h=tree;
            }else {if(arg>=begin-Prefix)return Invalid;arg=begin-arg-1;}
            const Byte depth=Byte((buf->depths[1+i/2]>>(4*(i%2)))&15);
            hit.entries[i]={begin,begin+length,arg,static_cast<unsigned>(h),kind,depth};
            begin+=length;
        }
        if(begin!=end || p!=stop)return Invalid;
        hit.number=num;return 0;
    }
    static unsigned Search(const Entry *data,unsigned count,Size at) {
        return unsigned(std::upper_bound(data,data+count,at,[](Size pos,const Entry &s){return pos<s.end;})-data);
    }
    Result Locate(Size at,Entry &entry){
        if(pending.start<=at && at<pending.end){entry=pending;return 0;}
        Size page{};const Entry *rows{};unsigned count{};
        if(auto rc=FindPage(at,page))return rc;
        if(auto rc=Page(page,rows,count))return rc;
        auto i=Search(rows,count,at);
        if(i==count||at<rows[i].start)return Invalid;
        entry=rows[i];return 0;
    }
    Result Depth(Size at,Size len,unsigned &value){
        Size end=at+len;
        value=end>pending.start?pending.depth:0;
        if(at>=pending.start || value>=MaxDepth)return 0;
        end=std::min(end,pending.start);
        Size page{};
        if(auto rc=FindPage(at,page))return rc;
        while(at<end) {
            if(page<pages){
                Size begin=Prefix,limit{},unused{};
                if(page)if(auto rc=Directory(page-1,begin,unused))return rc;
                if(auto rc=Directory(page,limit,unused))return rc;
                if(at==begin && end>=limit) {
                    Byte max{};
                    if(auto rc=Read(row_detail::Depths,page*buf->depths.size(),&max,1))return rc;
                    value=std::max(value,unsigned(max));at=limit;++page;
                    if(value>=MaxDepth)return 0;
                    continue;
                }
            }
            const Entry *data{};unsigned count{};
            if(auto rc=Page(page,data,count))return rc;
            unsigned i=Search(data,count,at);
            if(i==count || at<data[i].start)return Invalid;
            for(;i<count && at<end;++i){
                value=std::max(value,unsigned(data[i].depth));at=data[i].end;
                if(value>=MaxDepth)return 0;
            }
            ++page;
        }
        return 0;
    }
    void Var(Size x){
        while(x>=128){buf->encoding[encoded++]=Byte(x)|128;x>>=7;}buf->encoding[encoded++]=Byte(x);
    }
    Result FlushPage(){
        if(!active_rows)return 0;
        Byte d[16];
        row_detail::Store(d,8,pending.end);
        const auto offset=buf->files[row_detail::Pages].length;
        row_detail::Store(d+8,8,offset);
        if(auto rc=Append(row_detail::Dir,d,sizeof(d)))return rc;
        if(auto rc=Append(row_detail::Pages,buf->encoding.data(),encoded))return rc;
        buf->directory[pages%buf->directory.size()]={pending.end,offset};
        constexpr unsigned shift=Work::BucketShift;
        const auto last=(pending.end-1)>>shift;
        const auto first=std::max((active_start+((Size{1}<<shift)-1))>>shift,
                                  last+1-std::min<Size>(last+1,buf->boundary_page.size()));
        for(auto bucket=first;bucket<=last;++bucket)buf->boundary_page[bucket%buf->boundary_page.size()]=pages;
        if(active_rows==Block){
            buf->depths.fill(0);
            for(unsigned i=0;i<Block;++i){
                const auto depth=buf->active[i].depth;
                buf->depths[0]=std::max(buf->depths[0],depth);
                buf->depths[1+i/2]|=Byte(depth<<(4*(i%2)));
            }
            if(auto rc=Append(row_detail::Depths,buf->depths.data(),buf->depths.size()))return rc;
            auto &recent=buf->history[pages%buf->history.size()];
            recent.entries=buf->active;recent.number=pages;
        }
        ++pages;active_start=pending.end;active_rows=encoded=0;previous_source=previous_huff=0;
        return 0;
    }
    Result FlushRun(){
        if(!pending.end)return 0;
        const Size l=pending.end-pending.start-1;
        if(l>UINT64_MAX/4 || encoded>buf->encoding.size()-30)return Invalid;
        Var(l*4+pending.kind);
        if(pending.kind<2){Var(row_detail::Zig(previous_source,pending.origin));previous_source=pending.origin;}
        else if(pending.kind==2){Var(pending.origin);Var(row_detail::Zig(previous_huff,pending.huff));previous_huff=pending.huff;}
        else Var(pending.start-pending.origin-1);
        buf->active[active_rows++]=pending;++spans;
        return active_rows==Block?FlushPage():0;
    }
    Result Emit(unsigned kind,Size len,Size origin,unsigned huff,unsigned depth) {
        if(depth>15 || !len || !row_detail::Fits(position,len,logical))return Invalid;
        const Size end=position+len, delta=position-pending.start;
        const bool contiguous=kind==1?origin==pending.origin:origin>=pending.origin&&origin-pending.origin==delta;
        if(pending.end && kind==pending.kind && huff==pending.huff && contiguous) {
            pending.end=end;pending.depth=std::max(pending.depth,Byte(depth));
        } else {
            if(auto rc=FlushRun())return rc;
            pending={position,end,origin,huff,Byte(kind),Byte(depth)};
        }
        position=end;return 0;
    }
    Result Flatten(Size origin,Size len,bool terminal,unsigned hops=0){
        if(hops>16)return Invalid;
        while(len) {
            Entry s{};if(auto rc=Locate(origin,s))return rc;
            Size n=std::min(len,s.end-origin),delta=origin-s.start;
            if(s.kind!=3){
                if(auto rc=Emit(s.kind,n,s.origin+(s.kind==1?0:delta),s.huff,0))return rc;
            }else if(s.depth<=1 && !terminal){
                if(auto rc=Emit(3,n,origin,0,unsigned(s.depth)+1))return rc;
            }else{
                const Size distance=s.start-s.origin,phase=delta%distance;
                n=std::min(n,distance-phase);
                if(auto rc=Flatten(s.origin+phase,n,terminal,hops+1))return rc;
            }
            origin+=n;len-=n;
        }
        return 0;
    }
public:
    Rows(Io &storage,Size logical_size,bool use_warm_cache=true,bool title_mode=false):io(storage),logical(logical_size),buf(new(std::nothrow) Work){
        if(buf && use_warm_cache) {
            constexpr unsigned MiB=1024*1024;
            if(title_mode && logical_size>=256*MiB) {
                // The streaming decoder allocates its window on the first
                // frame. Keep enough contiguous heap for its 128 MiB window
                // and work buffers while attempting the optional larger rings.
                std::unique_ptr<Byte[]> decoder_space(new(std::nothrow) Byte[160*MiB]);
                if(decoder_space) {
                    if(buf->files[row_detail::Pages].Warm(64*MiB) &&
                       buf->files[row_detail::Depths].Warm(8*MiB) &&
                       buf->files[row_detail::Dir].Warm(2*MiB))return;
                    for(auto& file:buf->files)file.Cool();
                }
            }
            // Keep recently written compact spans and their directory/depth
            // entries in RAM. Each allocation is optional on low-heap applets.
            buf->files[row_detail::Pages].Warm(6*1024*1024);
            buf->files[row_detail::Depths].Warm(1024*1024);
            buf->files[row_detail::Dir].Warm(1024*1024);
        }
    }
    Size Position()const{return position;}
    Size SpanCount()const{return spans;}
    Size HuffCount()const{return trees;}
    Size BodyBytes()const{return buf?buf->files[0].length+buf->files[1].length+buf->files[2].length:0;}
    Result Huff(Size tree,unsigned tree_bytes,unsigned streams,Size data,unsigned data_bytes,unsigned literals,unsigned &id) {
        if(!buf)return NoMemory;
        if(finished || trees>UINT32_MAX || !tree_bytes || !data_bytes || !literals ||
           (streams!=1 && streams!=4))return Invalid;
        Byte h[32];row_detail::Store(h,8,tree);row_detail::Store(h+8,4,tree_bytes);
        row_detail::Store(h+12,4,streams);row_detail::Store(h+16,8,data);
        row_detail::Store(h+24,4,data_bytes);row_detail::Store(h+28,4,literals);
        if(auto rc=Append(row_detail::Huffman,h,sizeof(h)))return rc;
        id=static_cast<unsigned>(trees++);return 0;
    }
    Result Add(unsigned kind,Size len,Size origin,unsigned huff=0) {
        if(!buf)return NoMemory;
        if(finished || logical>INT64_MAX || kind>3 || origin>INT64_MAX ||
           !row_detail::Fits(position,len,logical))return Invalid;
        if(!len)return 0;
        if(kind!=3) {
            if((kind==2 && huff>=trees) || (kind!=2 && huff))return Invalid;
            return Emit(kind,len,origin,huff,0);
        }
        const Size start=position;
        if(origin>=start || origin<Prefix || huff)return Invalid;
        const Size period=start-origin,seed=std::min(len,period);
        Entry s{};if(auto rc=Locate(origin,s))return rc;
        if(s.end-origin>=len && s.kind!=3)return Emit(s.kind,len,s.origin+(s.kind==1?0:origin-s.start),s.huff,0);
        const bool distant=period>16*1024 && seed<=128;
        unsigned depth{};
        if(!distant){
            if(seed<=s.end-origin)depth=s.depth;
            else if(auto rc=Depth(origin,seed,depth))return rc;
            if(depth<MaxDepth)return Emit(3,len,origin,0,depth+1);
        }
        if(auto rc=Flatten(origin,seed,distant))return rc;
        if(len==seed)return 0;
        if(auto rc=Depth(start,seed,depth))return rc;
        return Emit(3,len-seed,start,0,depth+1);
    }
    Result Finish(){
        if(!buf)return NoMemory;
        if(finished || position!=logical || position<=Prefix)return Invalid;
        if(auto rc=FlushRun())return rc;
        if(auto rc=FlushPage())return rc;
        finished=true;return 0;
    }
    template<class Write> Result EmitBody(Write &&write){
        if(!finished || !buf)return Invalid;
        const Size dir_end=HeaderSize+buf->files[row_detail::Dir].length;
        if(BodyBytes()>INT64_MAX-HeaderSize)return Invalid;
        for(unsigned file=0;file<3;++file) {
            const auto limit=buf->files[file].length;
            for(Size at=0;at<limit;){
                const auto n=std::size_t(std::min<Size>(buf->transfer.size(),limit-at));
                if(auto rc=Read(file,at,buf->transfer.data(),n))return rc;
                if(file==row_detail::Dir) {
                    if(n%16)return Invalid;
                    for(std::size_t i=8;i<n;i+=16){
                        auto *p=buf->transfer.data()+i;
                        row_detail::Store(p,8,row_detail::Load(p,8)+dir_end);
                    }
                }
                if(auto rc=write(buf->transfer.data(),n))return rc;
                at+=n;
            }
        }
        for(auto &f:buf->files)f.Cool();
        return 0;
    }
};
}
