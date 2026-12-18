// SPDX-License-Identifier: GPL-3.0-or-later
#include "nexus/automatic_library.hpp"
#include "nexus/library_text.hpp"
#include "nexus/pc_direct_play.hpp"
#include "nexus/nx_Client.hpp"
#include "defines.hpp"
#include <cerrno>
#include <cstdio>
#include <dirent.h>

namespace sphaira::nexusapp {
namespace {
constexpr char Root[] = "/NexusLibrary";
constexpr char Automatic[] = "/NexusLibrary/automatic";
constexpr char Linked[] = "sdmc:/switch/nexusmanager/linked";
constexpr size_t MaxRecord = 128 * 1024;
bool Missing(Result rc) { return rc == MAKERESULT(140,205) || rc == MAKERESULT(2,1); }
std::string Digest(std::string_view bytes) {
    u8 hash[32];
    sha256CalculateHash(hash,bytes.data(),bytes.size());
    constexpr char hex[] = "0123456789abcdef";
    std::string result;
    for (auto b : hash) { result += hex[b >> 4]; result += hex[b & 15]; }
    return result;
}
Result EnsureDirectory(nexus::Client& usb, u64 generation, const char* dir) {
    nexus::Info info{};
    const auto rc = usb.Stat(generation,dir,info);
    if (Missing(rc)) return usb.CreateDirectory(generation,dir);
    R_TRY(rc);
    return info.directory ? 0 : nexus::Invalid;
}
Result ReadRecord(nexus::Client& usb,u64 gen,const std::string& path,u64 size,std::string& bytes) {
    R_UNLESS(size && size <= MaxRecord,nexus::Invalid);
    bytes.resize(size);
    u64 got{};
    R_TRY(usb.Read(gen,path,0,bytes.data(),bytes.size(),got));
    return got == size ? 0 : nexus::Invalid;
}
Result SaveRecord(nexus::Client& usb,u64 gen,const std::string& bytes,const std::atomic_bool& cancel) {
    const auto path = std::string(Automatic)+"/"+Digest(bytes)+".nxi";
    nexus::Info info{};
    const auto rc = usb.Stat(gen,path,info);
    if (R_SUCCEEDED(rc)) {
        std::string existing;
        R_UNLESS(!info.directory && info.size == bytes.size(),nexus::Invalid);
        R_TRY(ReadRecord(usb,gen,path,info.size,existing));
        return bytes == existing ? 0 : nexus::Invalid;
    }
    R_UNLESS(Missing(rc),rc);
    R_UNLESS(!cancel.load(),nexus::Unavailable);
    // A cancelled write reuses the same staging file for this digest on the next boot.
    const auto stage = path+".partial";
    const auto staged = usb.Stat(gen,stage,info);
    if (Missing(staged)) { R_TRY(usb.CreateFile(gen,stage,bytes.size())); }
    else { R_TRY(staged); R_UNLESS(!info.directory && info.size==bytes.size(),nexus::Invalid); }
    R_TRY(usb.Write(gen,stage,0,bytes.data(),bytes.size()));
    R_TRY(usb.Flush(gen));
    std::string readback;
    R_TRY(ReadRecord(usb,gen,stage,bytes.size(),readback));
    R_UNLESS(readback == bytes,nexus::Invalid);
    R_UNLESS(!cancel.load(),nexus::Unavailable);
    R_TRY(usb.RenameNew(gen,stage,path));
    return usb.Flush(gen);
}
Result CollectLocalLinks(nexus::Client& usb,u64 gen,nexus::sharedlibrary::Games& games,const std::atomic_bool& cancel) {
    DIR* dir = opendir(Linked);
    if (!dir) return errno == ENOENT ? 0 : nexus::Unavailable;
    ON_SCOPE_EXIT(closedir(dir));
    while (true) {
        errno = 0;
        const auto* entry = readdir(dir);
        if (!entry) return errno ? nexus::Unavailable : 0;
        uint64_t family{};
        if (!nexus::sharedlibrary::Title(entry->d_name,family)) continue;
        std::set<std::string> paths;
        R_TRY(LocalLinkedSourcePaths(family,paths));
        for (const auto& path : paths) {
            R_UNLESS(!cancel.load(),nexus::Unavailable);
            nexus::Info info{};
            const auto rc = usb.Stat(gen,path,info);
            if (Missing(rc)) continue;
            R_TRY(rc);
            const auto lower=nexus::files::Fold(path);
            if (!info.directory && info.size && (lower.ends_with(".nsp") || lower.ends_with(".xci")))
                games[family].paths.insert(path);
        }
    }
}
}
Result SaveAutomaticLibrary(const UsbImportScan& scan,const std::atomic_bool& cancel,const std::map<u64,std::string>& names) {
    R_UNLESS(scan.complete && !scan.ignored_meta && !scan.unreadable_ncas && !cancel.load(),nexus::Unavailable);
    nexus::Client usb;
    R_TRY(usb.Check(scan.generation));
    nexus::sharedlibrary::Games games;
    for (const auto& row : scan.titles) {
        if (row.record.application_id && !row.meta_path.empty() && row.status != UsbImportStatus::Incomplete)
            games[row.record.application_id].name = row.name;
    }
    R_TRY(CollectLocalLinks(usb,scan.generation,games,cancel));
    std::vector<PcDirectPlay> linked;
    R_TRY(ListPcDirectPlay(scan.generation,linked,&cancel,true));
    for (const auto& item : linked) games.try_emplace(item.family);
    if (games.empty()) return 0;
    R_TRY(EnsureDirectory(usb,scan.generation,Root));
    R_TRY(EnsureDirectory(usb,scan.generation,Automatic));
    for (const auto& [family,game] : games) {
        R_UNLESS(!cancel.load(),nexus::Unavailable);
        char id[17]; std::snprintf(id,sizeof(id),"%016llx",static_cast<unsigned long long>(family));
        const auto found = names.find(family);
        const auto name = found!=names.end() ? found->second : game.name.empty() ? std::string(id) : game.name;
        const std::string head = "NXLIB1\nG\t"+std::string(id)+"\t2\t"+nexus::librarytext::Display(name)+"\n";
        // Each package gets its own immutable record so a new DLC path adds one file.
        auto save = [&](const std::string& record) -> Result {
            nexus::sharedlibrary::Games validated;
            R_UNLESS(nexus::sharedlibrary::Parse(record,validated),nexus::Invalid);
            return SaveRecord(usb,scan.generation,record,cancel);
        };
        if (game.paths.empty()) R_TRY(save(head));
        for (const auto& path : game.paths)
            R_TRY(save(head+"P\t"+id+"\t"+path+"\n"));
    }
    return usb.Check(scan.generation);
}

Result ReadAutomaticLibrary(u64 gen,nexus::sharedlibrary::Games& games,size_t& damaged) {
    damaged=0;
    nexus::Client usb;
    std::vector<nexus::Entry> entries;
    const auto rc = usb.List(gen,Automatic,entries);
    if (Missing(rc)) return 0;
    R_TRY(rc);
    for (const auto& entry : entries) {
        std::string name = entry.name;
        if (entry.directory || name.size()!=68 || !name.ends_with(".nxi") ||
            !nexus::directplay::Hex(std::string_view(name).substr(0,64))) continue;
        std::string bytes;
        if (!entry.size || entry.size>MaxRecord) { ++damaged; continue; }
        R_TRY(ReadRecord(usb,gen,std::string(Automatic)+"/"+name,entry.size,bytes));
        nexus::sharedlibrary::Games one;
        if (name != Digest(bytes)+".nxi" || !nexus::sharedlibrary::Parse(bytes,one) || one.size()!=1) {
            ++damaged;
            continue;
        }
        const auto& [family,game] = *one.begin();
        auto& dest = games[family];
        dest.usb = true;
        if (dest.name.empty()) dest.name=game.name;
        for (const auto& path : game.paths) {
            nexus::Info info{};
            const auto found=usb.Stat(gen,path,info);
            if (Missing(found)) continue;
            R_TRY(found);
            if (!info.directory && info.size) dest.paths.insert(path);
        }
        R_UNLESS(dest.paths.size()<=nexus::directplay::MaxPackages && games.size()<=16384,nexus::Invalid);
    }
    return usb.Check(gen);
}
}
