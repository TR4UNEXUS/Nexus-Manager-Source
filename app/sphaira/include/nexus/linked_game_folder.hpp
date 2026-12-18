// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "nexus/batch.hpp"
#include "nexus/direct_play_limits.hpp"
#include "nexus/file_manager_core.hpp"

namespace nexus::linked_folder {
inline bool PartsDirectory(std::string_view name) {
    for(const auto part:{"base","base game","game","update","updates","dlc","dlcs","add-ons","addons"})
        if(package::EqualAscii(name,part))return true;
    return false;
}
inline bool Excluded(std::string_view name) {
    if(name.empty() || name.front()=='.' || name.front()=='$')return true;
    for(const auto system:{"System Volume Information","Nintendo","emuMMC","atmosphere","bootloader",
            "registered","placehld","private","config","switch","nexusmanager","nexus-pc","nexus-usb"})
        if(package::EqualAscii(name,system))return true;
    return false;
}
inline bool GameFolder(std::string_view folder) {
    if(!files::Safe(folder))return false;
    for(size_t at=1;at<folder.size();) {
        auto end=folder.find('/',at);
        if(end==folder.npos)end=folder.size();
        if(Excluded(folder.substr(at,end-at)))return false;
        at=end+1;
    }
    const auto leaf=folder.substr(folder.find_last_of('/')+1);
    for(const auto collection:{"games","library","packages","downloads","nsps","xcis","nsp","xci","nsz","xcz"})
        if(package::EqualAscii(leaf,collection))return false;
    return !PartsDirectory(leaf);
}

// A converted sibling and its original share a link destination. Still return
// both source paths so the linker can verify a pre-existing NSP before reuse.
inline std::string LinkPath(std::string path) {
    const auto kind=package::Classify(path);
    if(kind==package::Kind::Nsz || kind==package::Kind::Xcz)path.replace(path.size()-4,4,kind==package::Kind::Xcz?".xci":".nsp");
    return path;
}
inline constexpr size_t MaxSourcePaths=3*directplay::MaxPackages;
enum class FolderSource { Usb, Network };
// FAT32/exFAT expose only files and directories. Never traverse outside the selected
// game or follow unrecognised directory types. Publish the selection after a full scan.
template<class Entry,class List,class Check>
std::uint32_t Collect(const std::string& folder,std::vector<std::string>& paths,std::uint32_t invalid,List list,Check check,
                      FolderSource source=FolderSource::Usb) {
    paths.clear();
    if(source==FolderSource::Usb ? !GameFolder(folder) : !files::Canonical(folder))return invalid;
    struct Directory {std::string path;size_t depth;};
    std::vector<Directory> dirs{{folder,0}};
    std::vector<std::string> found;
    std::set<std::string> visited{files::Fold(folder)};
    std::set<std::string> destinations;
    size_t inspected{};
    for(size_t i=0;i<dirs.size();++i) {
        if(auto rc=check())return rc;
        const auto current=dirs[i];
        std::vector<Entry> entries;
        if(auto rc=list(current.path,entries))return rc;
        if(entries.size()>8192-inspected)return invalid;
        inspected+=entries.size();
        for(const auto& entry:entries) {
            const std::string_view name=entry.name;
            if(name.empty() || name.find('/')!=name.npos || name.find('\\')!=name.npos || entry.directory>1)return invalid;
            if(Excluded(name))continue;
            if(entry.directory && !current.depth && !PartsDirectory(name))continue;
            if(!entry.directory && (!package::Supported(name) || package::SplitPart(name)))continue;
            const auto path=files::Child(current.path,name);
            const bool valid=source==FolderSource::Usb?files::Safe(path):files::Canonical(path);
            if(!valid || !visited.insert(files::Fold(path)).second)return invalid;
            if(entry.directory) {
                if(dirs.size()>=128 || current.depth>=6)return invalid;
                dirs.push_back({path,current.depth+1});
            } else {
                destinations.insert(files::Fold(LinkPath(path)));
                if(!entry.size || found.size()>=MaxSourcePaths || destinations.size()>directplay::MaxPackages)return invalid;
                found.push_back(path);
            }
        }
    }
    if(auto rc=check())return rc;
    std::sort(found.begin(),found.end());
    paths.swap(found);
    return 0;
}
}
