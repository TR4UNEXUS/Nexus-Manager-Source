// SPDX-License-Identifier: GPL-3.0-or-later
#include "nexus/direct_play_library.hpp"
#include <cassert>
#include <iostream>
using namespace nexus::direct_play;
using Entry=nexus::files::Entry;
int main(){
    auto dir=[](std::string path){return Entry{path,0,true};};
    auto file=[](std::string path){return Entry{path,1024,false};};
    std::map<std::string,std::vector<Entry>> tree{
        {"/",{dir("/Games"),dir("/Nintendo"),dir("/Switch")}},
        {"/Games",{file("/Games/1.nsp"),file("/Games/2.xci"),dir("/Games/other")}},
        {"/Games/other",{dir("/Games/other/released"),file("/Games/other/readme.txt")}},
        {"/Games/other/released",{file("/Games/other/released/3.NSP")}},
        {"/Nintendo",{file("/Nintendo/4.nsp")}},
        {"/Switch",{file("/Switch/5.nsp")}}};
    auto list=[&](const auto& path,auto& entries){entries=tree.at(path);return 0u;};
    std::vector<Entry> out;
    assert(!Find("/",true,false,out,list,[]{return 0u;},1) && out.size()==4);
    assert(!Find("/",true,true,out,list,[]{return 0u;},1) && out.size()==3);
    assert(!Find("/",false,false,out,list,[]{return 0u;},1) && out.size()==5);
    assert(!Find("/Games",true,false,out,list,[]{return 0u;},1) && out.size()==3);
    assert(Find("/Games",true,false,out,list,[]{return 7u;},1)==7 && out.empty());
    tree["/Empty"]={};assert(!Find("/Empty",true,true,out,list,[]{return 0u;},1) && out.empty());
    tree["/Bad"]={file("/Outside/file.nsp")};assert(Find("/Bad",true,false,out,list,[]{return 0u;},1)==1);
    Library lib;
    auto add=[&](const char* path,std::vector<Record> records){return lib.Add(file(path),records,path);};
    assert(add("/A.nsp",{{100,100,0,0x80}}));
    assert(add("/B.xci",{{200,200,0,0x80},{200,201,3,0x81}}));
    assert(add("/unrelated-name.nsp",{{100,101,2,0x81}}));
    assert(add("/A-new.nsp",{{100,101,3,0x81}}));
    assert(add("/dlc1.nsp",{{100,102,0,0x82}}));
    assert(add("/dlc2.nsp",{{100,103,1,0x82}}));
    assert(!add("/mixed.xci",{{100,100,0,0x80},{200,200,0,0x80}}));
    assert(!add("/invalid.nsp",{}));
    auto chosen=lib.games.at(100).CurrentPackages();
    assert(chosen.size()==4 && chosen[0].path=="/A.nsp" && chosen[1].path=="/A-new.nsp");
    assert(lib.games.size()==2 && lib.games.at(200).CurrentPackages().size()==1);
    assert(add("/duplicate-new.nsp",{{100,101,3,0x81}}));
    assert(lib.games.at(100).CurrentPackages().size()==5); // linker checks equal revisions for conflicts
    std::cout<<"PASS recursive folder scans, local and network roots, cancellation, two distinct games, newest update, DLC and conflicting owners\n";
}
