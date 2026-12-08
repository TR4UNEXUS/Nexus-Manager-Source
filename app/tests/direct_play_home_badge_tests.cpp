#include "nexus/direct_play_badge.hpp"
#include "nexus/badge_format.hpp"
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "../vendor/stb/stb_image_write.h"
#include <cassert>
#include <fstream>
#include <set>
#include <vector>
#include <string>

int main(int argc,char** argv) {
    using namespace nexus_badge;
    constexpr std::uint64_t id=0x0100000000012345ULL;
    for(unsigned size:{174u,256u}){
        std::vector<std::uint8_t> original(size*size*4,139);
        if(argc==2){
            std::ifstream src(std::string(argv[1])+"/cover-"+std::to_string(size)+".rgba",std::ios::binary);
            src.read(reinterpret_cast<char*>(original.data()),original.size());
            assert(src.gcount()==static_cast<std::streamsize>(original.size()));
        }
        std::set<std::vector<std::uint8_t>> distinct;
        for(unsigned k=4;k<=9;k++){
            auto h=Header{};std::memcpy(h.magic,"NXUBDG1",8);h.version=1;h.header_size=sizeof(h);
            h.title=id;h.original_size=64;h.jpeg_size=64;h.dimension=size;h.flags=k;
            assert(Valid(h,id,sizeof(h)+64));
            auto icon=original;
            assert(PaintDirectPlay(icon.data(),icon.size(),size,Style(k)));
            assert(std::equal(original.begin(),original.begin()+(size*200/256)*size*4,icon.begin()));
            for(size_t a=3;a<icon.size();a+=4)assert(icon[a]==original[a]);
            assert(icon!=original && distinct.insert(icon).second);
            std::vector<unsigned char> jpeg;
            auto write=[](void* context,void* data,int count){
                auto& bytes=*static_cast<std::vector<unsigned char>*>(context);
                auto* b=static_cast<unsigned char*>(data);bytes.insert(bytes.end(),b,b+count);
            };
            assert(stbi_write_jpg_to_func(write,&jpeg,size,size,4,icon.data(),93));
            assert(jpeg.size()<=MaxJpeg && Jpeg(jpeg.data(),jpeg.size(),size));
            if(argc==2){
                std::ofstream jpg(std::string(argv[1])+"/badge-"+std::to_string(size)+"-"+std::to_string(k)+".jpg",std::ios::binary);
                jpg.write(reinterpret_cast<const char*>(jpeg.data()),jpeg.size());
                std::ofstream out(std::string(argv[1])+"/badge-"+std::to_string(size)+"-"+std::to_string(k)+".rgba",std::ios::binary);
                out.write(reinterpret_cast<const char*>(icon.data()),icon.size());
            }
            h.flags=10;assert(!Valid(h,id,sizeof(h)+64));
        }
        for(auto bad:{Style(1),Style(2),Style::UsbGame,Style(99)}){
            auto img=original;assert(!PaintDirectPlay(img.data(),img.size(),size,bad) && img==original);
        }
        assert(!PaintDirectPlay(original.data(),original.size()-4,size,Style::SmbSd));
    }
}
