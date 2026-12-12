// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "nexus/file_manager_core.hpp"
#include "nexus/localize.hpp"
#include "nexus/network_browser_model.hpp"
namespace nexus::direct_play {
template<class Open,class Scan>
std::vector<network::browser::Row> FolderRows(const std::string& path,const std::vector<files::Entry>& folders,Open open,Scan scan){
    using namespace network::browser;
    std::vector<Row> rows;
    rows.push_back({"Scan this folder"_nx,"Include subfolders"_nx,Kind::Action,[scan,path]{scan(path);}});
    for(const auto& child:folders){
        if(!child.directory)continue;
        const auto& next=child.path;
        Row row{files::Leaf(next),"Folder"_nx,Kind::Folder,[open,next]{open(next);}};
        row.scan_folder=[scan,next]{scan(next);};
        rows.push_back(std::move(row));
    }
    return rows;
}
}
