// SPDX-License-Identifier: GPL-3.0-or-later
#include "nexus/direct_play_library.hpp"
#include "nexus/direct_play_request.hpp"
#include "nexus/shared_library_format.hpp"
#include "nexus/package_reference.hpp"
#include <cassert>
#include <fstream>
#include <iostream>

using namespace nexus;
constexpr uint64_t app=0x0100000000020000;
constexpr auto family="0100000000020000";

void Check(size_t count,const std::string& input) {
    directplay::Request request;
    assert(directplay::Parse(input,family,request));
    assert(request.files.size()==count);
    direct_play::Library library;
    package_reference::Family selected;
    std::string shared="NXLIB1\nG\t0100000000020000\t2\tCapacity\n";
    struct Child {std::string name; uint64_t size; bool directory;};
    std::vector<Child> folder;
    for(size_t i=0;i<count;++i){
        const auto& f=request.files[i];
        const auto id=i==0 ? app : i==1 ? app+0x800 : app+0x1000+i-1;
        const uint8_t type=i==0?0x80:i==1?0x81:0x82;
        assert(selected.Add(app,type,id,0,i));
        assert(library.Add({f.path,f.size,false},{{app,id,0,type}},"Capacity"));
        shared+="P\t0100000000020000\t"+f.path+"\n";
        folder.push_back({f.path.substr(f.path.find_last_of('/')+1),f.size,false});
    }
    assert(selected.records.size()==count && library.games.size()==1);
    assert(library.games.at(app).CurrentPackages().size()==count);
    assert(!selected.Add(app+0x2000,0x82,app+0x3200,0,count));
    sharedlibrary::Games restored;
    assert(sharedlibrary::Parse(shared,restored) && restored.at(app).paths.size()==count);
    std::vector<std::string> paths;
    auto collect=[&](auto mode){
        return linked_folder::Collect<Child>(request.folder,paths,7,
            [&](const auto&,auto& out){out=folder;return 0u;},[]{return 0u;},mode);
    };
    for(auto mode:{linked_folder::FolderSource::Usb,linked_folder::FolderSource::Network}){
        assert(collect(mode)==0 && paths.size()==count);
    }
    if(count==directplay::MaxPackages){
        auto sibling=folder.front().name;
        sibling.back()='z';
        folder.push_back({sibling,1,false});
        assert(collect(linked_folder::FolderSource::Usb)==0 && paths.size()==count+1);
        folder.push_back({"excess.nsp",1,false});
        assert(collect(linked_folder::FolderSource::Usb)==7 && paths.empty());
        assert(!sharedlibrary::Parse(shared+"P\t0100000000020000\t/Games/Capacity/excess.nsp\n",restored));
        assert(!directplay::Parse(input+"1\t/Games/Capacity/excess.nsp\n",family,request) && request.files.empty());
    }
    assert(!directplay::Parse(input+"1\t/Games/Other/foreign.nsp\n",family,request));
    assert(!directplay::Parse(input+"1\t/Games/Capacity/../escape.nsp\n",family,request));
    std::cout<<"One game, update and "<<count-2<<" DLC passed import, scan, grouping and backup checks\n";
}
int main(int argc,char** argv) {
    static_assert(directplay::MaxPackages==1024);
    for(size_t n:{266,1024}){
        std::string request="NXDP1\n0100000000020000\n"+std::string(32,'a')+"\n/Games/Capacity\n";
        for(size_t i=0;i<n;++i)request+="4\t/Games/Capacity/"+std::string(220,'x')+std::to_string(i)+".nsp\n";
        Check(n,request);
        if(argc==2){
            std::ifstream file(std::string(argv[1])+"/"+std::to_string(n)+".link",std::ios::binary);
            assert(file);
            std::string body{std::istreambuf_iterator<char>(file),{}};
            Check(n,body);
        }
    }
}
