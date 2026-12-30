// SPDX-License-Identifier: GPL-3.0-or-later
#include "nexus/linked_ncz_reader.hpp"
#include <vector>
#include <iostream>
#include <cassert>

using namespace nexus::linked_ncz;
using Bytes=std::vector<Byte>;

static void put(Bytes& out,Size n,unsigned width=8){
    for(unsigned i=0;i<width;i++)out.push_back(Byte(n>>(8*i)));
}
static Bytes header(Size body){
    Bytes b(Prefix,0xa6);
    for(auto c:std::string_view("NCZSECTN"))b.push_back(c);
    put(b,1);put(b,Prefix);put(b,body);put(b,1);
    b.resize(Prefix+80);
    return b;
}
static Bytes pack(const Byte* src,Size length){
    Bytes b(ZSTD_compressBound(length));
    const auto n=ZSTD_compress(b.data(),b.size(),src,length,3);
    assert(!ZSTD_isError(n));b.resize(n);return b;
}
static void test(const Bytes& source,const Bytes& original,bool expect){
    Bytes result;
    auto rc=Decode(source.size(),original.size()+Prefix,[&](Size at,void* dst,size_t n){
        assert(at<=source.size() && n<=source.size()-at);
        std::memcpy(dst,source.data()+at,n);return 0u;
    },[&](const Byte* data,size_t n){
        result.insert(result.end(),data,data+n);return 0u;
    },[](auto...){assert(false);return 1u;});
    if(!expect){assert(rc);return;}
    assert(!rc&&result.size()==original.size()+Prefix);
    assert(std::equal(source.begin(),source.begin()+Prefix,result.begin()));
    assert(std::equal(original.begin(),original.end(),result.begin()+Prefix));
}
int main(){
    assert(ZSTD_versionNumber()==10600);
    for(Size n:{Chunk-1,Chunk,Chunk+1,Chunk*3,Chunk*3+513}){
        Bytes plain(n);
        for(Size i=0;i<n;++i)plain[i]=Byte(i/31);
        for(unsigned frames:{1,2}){
            auto image=header(n);
            for(unsigned i=0;i<frames;++i){
                auto part=pack(plain.data()+i*n/frames,(i+1)*n/frames-i*n/frames);
                image.insert(image.end(),part.begin(),part.end());
            }
            test(image,plain,true);image.pop_back();test(image,plain,false);
        }
        auto blocks=header(n);
        for(auto c:std::string_view("NCZBLOCK"))blocks.push_back(c);
        blocks.insert(blocks.end(),{2,1,0,16});
        const Size cap=65536,count=(n-1)/cap+1;
        put(blocks,count,4);put(blocks,n);
        Bytes bytes;
        for(Size i=0;i<count;++i){
            auto packed= i+1==count ? Bytes(plain.begin()+i*cap,plain.end()) : pack(plain.data()+i*cap,cap);
            put(blocks,packed.size(),4);
            bytes.insert(bytes.end(),packed.begin(),packed.end());
        }
        blocks.insert(blocks.end(),bytes.begin(),bytes.end());
        test(blocks,plain,true);
        blocks.push_back(0);test(blocks,plain,false);blocks.pop_back();
        blocks.pop_back();test(blocks,plain,false);
    }
    std::cout<<"PASS Zstandard "<<ZSTD_versionString()<<" solid, concatenated and mixed raw/block NCZ, exact output boundaries and malformed inputs\n";
}
