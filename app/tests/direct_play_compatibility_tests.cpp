// SPDX-License-Identifier: GPL-3.0-or-later
#include "nexus/library_text.hpp"
#include "nexus/direct_play_library.hpp"
#include "nexus/content_compat_core.hpp"
#include "nexus/network_play_route.hpp"
#include "nexus/usb_library_health.hpp"
#include <cassert>
#include <iostream>

using namespace nexus;
using files::Entry;
static void library_states(){
    using namespace library;
    repair::Indexes db;
    assert(Inspect({})==State::New && BeforeBackup(State::New)==NoGames);
    assert(Inspect(repair::Encode(db))==State::Empty);
    assert(Resolve(State::New,true,false)==State::Restore);
    assert(BeforeLink(State::Restore)==NeedsRestore && BeforeLink(State::New)==0);
    assert(Resolve(State::New,false,true)==State::Partial);
    db.titles[17]=0;
    db.mappings[17]={recovery::Id{1},recovery::Id{2},recovery::Id{3}};
    assert(Inspect(repair::Encode(db))==State::MissingLinks);
    for(auto& ref:db.mappings.at(17))db.content.insert(ref);
    auto snapshot=repair::Encode(db);
    assert(Inspect(snapshot)==State::Ready && !BeforeBackup(State::Ready));
    auto old=snapshot;
    old[1].data[4]=1;old[1].data.erase(old[1].data.begin()+24,old[1].data.begin()+40);
    assert(Inspect(old)==State::MissingLinks);
    assert(BeforeBackup(State::MissingLinks)==Incomplete);
    snapshot[0]={};
    assert(Inspect(snapshot)==State::Partial && BeforeLink(State::Partial)==Incomplete);
    snapshot[1].data.pop_back();
    assert(Inspect(snapshot)==State::Damaged && BeforeLink(State::Damaged)==Incomplete);
    db.titles.at(17)=17;
    assert(Inspect(repair::Encode(db))==State::Damaged);
    unsigned char hash[32]{1},wrong[16]{2};
    const std::string raw="02000000000000000000000000000000";
    assert(compat::LinkedNameMatches(raw+".nca",wrong,false,nullptr,0xc00));
    assert(!compat::LinkedNameMatches(raw+".nca",hash,false,hash,0xc00));
    assert(compat::LinkedNameMatches(raw+".nca",hash,true,hash,0xc00));
    assert(!compat::LinkedNameMatches(raw+".nca",hash,true,wrong,0xc00));
    assert(!compat::LinkedNameMatches(raw+".nca",hash,true,hash,17*1024*1024));
    assert(!compat::LinkedNameMatches(raw+".ncz",hash,true,hash,0xc00));
}
static void network(){
    using namespace direct_play;
    const std::string root="/Games/東京 🎮™®/Ä @ + é 中文 ／";
    const std::vector<Entry> orig{{root+".NSZ",421},{root+".xcz",700},{root+" DLC.nsp",15}};
    auto parts=orig;
    std::map<std::string,Entry> folder;
    for(auto& e:orig)folder[e.path]=e;
    unsigned writes=0;
    auto prepare=[&](bool allow,bool cancel=false){
        return PrepareRemote(parts,allow,[&]{return cancel?4u:0u;},
           [&](auto& path,Entry& out,bool& found){
               found=folder.contains(path);if(found)out=folder.at(path);return 0u;
           },[&](auto& e){++writes;auto p=linked_folder::LinkPath(e.path);folder[p]={p,e.size*2};return 0u;},1,2);
    };
    assert(prepare(false)==1&&prepare(true,true)==4&&!writes);
    folder[root+".nsp"]={root+".nsp",111};
    assert(prepare(true)==2&&!writes);
    folder.erase(root+".nsp");folder.at(orig.front().path).size++;
    assert(prepare(true)==1&&!writes);
    folder[orig.front().path]=orig.front();
    assert(!prepare(true)&&writes==2&&parts.size()==3);
    assert(parts[0].path==root+".nsp"&&parts[0].size==842);
    assert(parts[1].path==root+".xci"&&parts[1].size==1400);
    assert(parts[2].path==orig[2].path&&folder.size()==5);
    for(auto& e:orig)assert(folder.at(e.path).size==e.size);
    for(auto& e:parts){
        netplay::Route r{};r.size=4096;r.version=1;
        assert(netplay::Set(r.host,"nas")&&netplay::Set(r.share,"ゲーム™")&&netplay::Set(r.profile,"®測試"));
        assert(netplay::Set(r.path,e.path)&&netplay::Sane(r)&&r.path==e.path);
        r.nfs=1;assert(netplay::Sane(r)&&r.path==e.path);
        assert(files::Canonical(e.path)&&files::Safe(e.path));
    }
    unsigned char dest[4096]{};
    auto rc=ReadSample([](auto at,void* dst,auto count,auto& got){
        got=std::min<std::uint64_t>(count,13);
        for(unsigned i=0;i<got;++i)static_cast<unsigned char*>(dst)[i]=(at+i)%251;return 0u;
    },147,dest,sizeof(dest),73);
    assert(rc==0);
    for(unsigned i=0;i<sizeof(dest);++i)assert(dest[i]==(147+i)%251);
    assert(ReadSample([](auto,auto,auto,auto&){return 0u;},0,dest,8,73)==73);
    assert(ReadSample([](auto,auto,auto n,auto& got){got=n+1;return 0u;},0,dest,8,73)==73);
    assert(ReadSample([](auto,auto,auto,auto&){return 55u;},0,dest,8,73)==55);
}
int main(){
    library_states();network();
    std::cout<<"PASS map states, alias boundaries, USB and NAS paths, conversion consent, short reads\n";
}
