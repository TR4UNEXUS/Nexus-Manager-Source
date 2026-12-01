// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <span>
#include <strings.h>
#include <vector>

namespace nexus::game_order {
enum class Storage {All, Sd, Usb, Internal, Unknown};
enum class Sort {Name, Largest, Smallest, Location};

template<class Game>
auto Arrange(std::vector<Game>& catalog,Storage filter,Sort order){
    // The physical scan can find content for the same title on more than one device.
    constexpr std::array<size_t,3> devices{0,2,1};
    auto present=[](const Game& g,size_t i){
        return (g.size_known[i]&&g.installed_bytes[i]>0)||(g.location_checked&&g.bytes[i]>0);
    };
    auto location=[&](const Game& g){
        for(size_t i=0;i<devices.size();++i)if(present(g,devices[i]))return Storage(i+1);
        return Storage::Unknown;
    };
    auto end=std::partition(catalog.begin(),catalog.end(),[&](const Game& g){
        if(filter==Storage::All)return true;
        if(filter==Storage::Unknown)return location(g)==Storage::Unknown;
        return present(g,devices[size_t(filter)-1]);
    });
    auto bytes=[&](const Game& g){
        uint64_t total{};
        for(size_t i=0;i<devices.size();++i){
            if(filter!=Storage::All&&filter!=Storage(i+1))continue;
            const auto drive=devices[i];
            if(g.size_known[drive])total+=g.installed_bytes[drive];
        }
        return total;
    };
    std::sort(catalog.begin(),end,[&](const Game& a,const Game& b){
        if(order==Sort::Location && location(a)!=location(b))return location(a)<location(b);
        if(order==Sort::Largest || order==Sort::Smallest){
            auto x=bytes(a),y=bytes(b);
            if(x!=y){if(!x||!y)return x!=0;return order==Sort::Largest?x>y:x<y;}
        }
        const int by_name=strcasecmp(a.name.c_str(),b.name.c_str());
        return by_name?by_name<0:a.id<b.id;
    });
    return std::span<Game>(catalog.begin(),end);
}
}

