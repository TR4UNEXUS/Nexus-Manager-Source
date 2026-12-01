// SPDX-License-Identifier: GPL-3.0-or-later
#include <nexus/prepared_usb_member.hpp>
#include <nexus/prepared_usb_path.hpp>
#include <nexus/file_manager_core.hpp>
#include <nexus/package.hpp>
#include "defines.hpp"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <charconv>
#include <new>
#include <set>

namespace nexus {
namespace {
std::mutex stage_mutex;
std::set<std::string> active_stages;

bool Missing(Result rc) {
    return rc == MAKERESULT(140,205) || rc == MAKERESULT(2,1);
}

Result EnsureDirectory(Client& usb,u64 generation,const std::string& path) {
    Info info{};
    Result rc=usb.Stat(generation,path,info);
    if (Missing(rc)) {
        const Result created=usb.CreateDirectory(generation,path);
        rc=usb.Stat(generation,path,info);
        if (R_FAILED(rc) && R_FAILED(created)) return created;
    }
    R_TRY(rc);
    return info.directory ? 0 : Invalid;
}

bool Abandoned(const std::string& path,u64 owner,u64 current) {
    if (owner == current) {
        std::lock_guard lock(stage_mutex);
        return !active_stages.contains(path);
    }
    // Ask Horizon, never infer death from a slow decode, file age or a PID counter.
    // If a launch context lacks pm:info, leave the other process's work intact.
    if (R_FAILED(pminfoInitialize())) return false;
    u64 program{};
    Result rc = pminfoGetProgramId(&program,owner);
    pminfoExit();
    return rc == MAKERESULT(15,1);
}
}

bool UsbReportsFat32(u64 generation) {
    FILE* report=fopen("sdmc:/atmosphere/logs/usb_storage_status.txt","r");
    if(!report)return false;
    bool fat32=false;
    u64 recorded{};
    char line[256]{};
    while(fgets(line,sizeof(line),report)){
        std::string_view field(line,std::strcspn(line,"\r\n"));
        if(field=="filesystem=fat32")fat32=true;
        constexpr std::string_view prefix="media_generation=";
        if(field.starts_with(prefix)){
            field.remove_prefix(prefix.size());
            const auto end=field.data()+field.size();
            const auto parsed=std::from_chars(field.data(),end,recorded);
            if(parsed.ec!=std::errc{} || parsed.ptr!=end)recorded=0;
        }
    }
    fclose(report);
    return fat32 && recorded==generation;
}

PreparedUsbMember::~PreparedUsbMember() { ReleaseTemporary(true); }

void PreparedUsbMember::ReleaseTemporary(bool remove) {
    if (temporary.empty()) return;
    if (remove) {
        const Result rc=usb->DeletePreparedTemporary(generation,temporary);
        if (R_FAILED(rc) && !Missing(rc)) Log("link-prepare-temp-cleanup",rc);
    }
    std::lock_guard lock(stage_mutex);
    active_stages.erase(temporary);
    temporary.clear();
}

Result PreparedUsbMember::AcquireTemporary(const std::string& shard,const std::string& name,const Check& check) {
    u64 pid{};
    R_TRY(svcGetProcessId(&pid,CUR_PROCESS_HANDLE));
    R_UNLESS(pid,Invalid);
    R_TRY(EnsureDirectory(*usb,generation,"/registered"));
    R_TRY(EnsureDirectory(*usb,generation,shard));
    std::vector<Entry> entries;
    R_TRY(usb->List(generation,shard,entries));
    const std::string prefix=shard+"/";
    for (const auto& entry:entries) {
        if (entry.directory || !std::string_view(entry.name).starts_with(prepared_paths::Prefix)) continue;
        if (check) R_TRY(check());
        std::string path=prefix+entry.name;
        std::string_view content;
        std::uint64_t owner{};
        if (prepared_paths::Parse(path,content,owner) && content==name && Abandoned(path,owner,pid)) {
            const Result rc=usb->DeletePreparedTemporary(generation,path);
            if (R_FAILED(rc) && !Missing(rc)) return rc;
        }
    }
    Space space{};
    R_TRY(usb->GetSpace(generation,space));
    R_UNLESS(space.free >= size,PreparedNoSpace);
    if (check) R_TRY(check());
    u64 nonce{};
    randomGet(&nonce,sizeof(nonce));
    char suffix[40]{};
    std::snprintf(suffix,sizeof(suffix),"-%016llx-%016llx.tmp",
                  static_cast<unsigned long long>(pid),static_cast<unsigned long long>(nonce));
    const auto path=prefix+std::string(prepared_paths::Prefix)+name+suffix;
    // CreateFile uses FatFs CREATE_ALWAYS. Only issue it for an unused name in
    // the current process's namespace. Reserve before creation for parallel tasks.
    {
        std::lock_guard lock(stage_mutex);
        R_UNLESS(active_stages.insert(path).second,Invalid);
    }
    Info existing{};
    Result rc=usb->Stat(generation,path,existing);
    if (!Missing(rc)) {
        std::lock_guard lock(stage_mutex);
        active_stages.erase(path);
        return R_FAILED(rc) ? rc : Invalid;
    }
    temporary=path;
    // Preallocation can create the file and then fail with a partial extent.
    // Keeping ownership before this call lets the destructor reclaim it.
    return usb->CreateFile(generation,temporary,size);
}

Result PreparedUsbMember::Begin(Client& io,u64 gen,const NcmContentId& content,const std::string& path,
                                u64 length,const u8* hash,const Check& check,const Progress& progress) {
    R_UNLESS(!usb && gen && length && length <= INT64_MAX && RegisteredFilePath(path),Invalid);
    std::string_view filename(path);
    const auto slash=path.find_last_of('/');
    filename.remove_prefix(slash+1);
    static_assert(sizeof(content)==16);
    constexpr char hex[]="0123456789abcdef";
    std::memcpy(id.data(),&content,id.size());
    std::string name;
    for (const u8 value:id) { name.push_back(hex[value>>4]); name.push_back(hex[value&15]); }
    R_UNLESS(filename==name+".nca",Invalid);
    // Check the canonical shard too, before creating any directories.
    u8 dir_hash[32]{};
    sha256CalculateHash(dir_hash,id.data(),id.size());
    char shard_path[32]{};
    std::snprintf(shard_path,sizeof(shard_path),"/registered/%08X",unsigned(dir_hash[0]));
    R_UNLESS(path.substr(0,slash)==shard_path,Invalid);
    if (hash) {
        R_UNLESS(!std::memcmp(id.data(),hash,id.size()),Invalid);
        std::memcpy(expected.data(),hash,expected.size()); has_hash=true;
    }
    usb=&io; generation=gen; size=length; canonical=path;
    if (check) R_TRY(check());
    Info info{};
    Result rc=usb->Stat(generation,canonical,info);
    if (R_SUCCEEDED(rc)) {
        R_UNLESS(!info.directory && info.size==size,Invalid);
        R_TRY(Verify(canonical,check,progress));
        written=size;
        verified=true;
        return 0;
    }
    if (!Missing(rc)) return rc;
    return AcquireTemporary(shard_path,name,check);
}

// A package uses the same temporary ownership and interrupted-write recovery as
// content preparation. Its destination is published with a no-replace rename.
Result PreparedUsbMember::BeginPackage(Client& io,u64 gen,const std::string& dest,u64 length,const Check& check) {
    R_UNLESS(!usb && gen && length && length<=INT64_MAX && files::Safe(dest) &&
             (package::Classify(dest)==package::Kind::Nsp || package::Classify(dest)==package::Kind::Xci),Invalid);
    usb=&io;generation=gen;size=length;canonical=dest;package_mode=true;
    sha256ContextCreate(&package_hash);
    const auto folded=files::Fold(dest);
    u8 hash[32];sha256CalculateHash(hash,folded.data(),folded.size());
    char name[33]{},shard[32]{};
    for(size_t i=0;i<16;++i)std::snprintf(name+2*i,3,"%02x",unsigned(hash[i]));
    std::snprintf(shard,sizeof(shard),"/registered/%08X",unsigned(hash[0]));
    return AcquireTemporary(shard,name,check);
}

Result PreparedUsbMember::PublishPackage(const std::vector<u8>& header,const Check& check,const Progress& progress) {
    R_UNLESS(package_mode && !temporary.empty() && written==size && !header.empty() && header.size()<=size &&
             (package::Classify(canonical)==package::Kind::Nsp || package::Classify(canonical)==package::Kind::Xci),Invalid);
    R_TRY(usb->Flush(generation));
    Info info{};R_TRY(usb->Stat(generation,temporary,info));
    R_UNLESS(!info.directory && info.size==size,Invalid);
    Sha256Context readback{};
    sha256ContextCreate(&readback);
    std::vector<u8> buffer(std::min<u64>(512*1024,size));
    for(u64 pos=0;pos<size;) {
        if(check)R_TRY(check());
        const size_t count=std::min<u64>(buffer.size(),size-pos);
        u64 actual{};R_TRY(usb->Read(generation,temporary,pos,buffer.data(),count,actual));
        R_UNLESS(actual==count,Invalid);
        if(pos<header.size())R_UNLESS(!std::memcmp(buffer.data(),header.data()+pos,
            std::min<u64>(count,header.size()-pos)),Invalid);
        sha256ContextUpdate(&readback,buffer.data(),count);
        pos+=count;
        if(progress)progress(pos,size);
    }
    std::array<u8,32> intended{},actual{};
    sha256ContextGetHash(&package_hash,intended.data());
    sha256ContextGetHash(&readback,actual.data());
    R_UNLESS(intended==actual,Invalid);
    if(check)R_TRY(check());
    R_TRY(usb->RenameNew(generation,temporary,canonical));
    ReleaseTemporary(false);
    R_TRY(usb->Flush(generation));
    return usb->Check(generation);
}

Result PreparedUsbMember::Append(const void* buf,size_t bytes) {
    R_UNLESS(!temporary.empty() && !verified && bytes<=size-written && (!bytes || buf),Invalid);
    if (!bytes) return 0;
    R_TRY(usb->Write(generation,temporary,written,buf,bytes));
    if(package_mode)sha256ContextUpdate(&package_hash,buf,bytes);
    written+=bytes;
    return 0;
}

Result PreparedUsbMember::Verify(const std::string& path,const Check& check,const Progress& progress) {
    Info info{};
    R_TRY(usb->Stat(generation,path,info));
    R_UNLESS(!info.directory && info.size==size,Invalid);
    const size_t chunk=std::min<u64>(TransferSize,size);
    std::unique_ptr<u8[]> buffer(new(std::nothrow) u8[chunk]);
    R_UNLESS(buffer,MAKERESULT(Module_Libnx,LibnxError_OutOfMemory));
    Sha256Context hash{};
    sha256ContextCreate(&hash);
    if (progress) progress(0,size);
    for (u64 offset=0; offset<size;) {
        if (check) R_TRY(check());
        const size_t bytes=std::min<u64>(chunk,size-offset);
        u64 actual{};
        R_TRY(usb->Read(generation,path,offset,buffer.get(),bytes,actual));
        R_UNLESS(actual==bytes,Invalid);
        sha256ContextUpdate(&hash,buffer.get(),bytes);
        offset+=bytes;
        if (progress) progress(offset,size);
    }
    std::array<u8,32> found{};
    sha256ContextGetHash(&hash,found.data());
    R_UNLESS(!std::memcmp(found.data(),id.data(),id.size()) && (!has_hash || found==expected),Invalid);
    R_TRY(usb->Check(generation));
    digest=found;
    return 0;
}

Result PreparedUsbMember::Finish(const Check& check,const Progress& progress) {
    if (verified) return usb->Check(generation);
    R_UNLESS(!temporary.empty() && written==size,Invalid);
    if (check) R_TRY(check());
    R_TRY(usb->Flush(generation));
    R_TRY(Verify(temporary,check,progress));
    verified=true;
    return 0;
}

Result PreparedUsbMember::Read(u64 offset,void* buf,size_t bytes,u64& actual) const {
    actual=0;
    R_UNLESS(verified && offset<=size && (!bytes || buf),Invalid);
    bytes=std::min<u64>(bytes,size-offset);
    if (!bytes) return usb->Check(generation);
    return usb->Read(generation,temporary.empty()?canonical:temporary,offset,buf,bytes,actual);
}

Result PreparedUsbMember::Publish(const Check& check,const Progress& progress) {
    R_UNLESS(verified && written==size,Invalid);
    if (check) R_TRY(check());
    if (!temporary.empty()) {
        const Result moved=usb->RenameNew(generation,temporary,canonical);
        if (R_SUCCEEDED(moved)) ReleaseTemporary(false);
        else {
            // Another part or installer may have completed the same NCA. Only
            // accept an existing destination after verifying its actual bytes.
            Info info{};
            const auto rc=usb->Stat(generation,canonical,info);
            if (R_FAILED(rc)) return Missing(rc)?moved:rc;
            R_TRY(Verify(canonical,check,progress));
            ReleaseTemporary(true);
        }
        R_TRY(usb->Flush(generation));
    }
    Info info{};
    R_TRY(usb->Stat(generation,canonical,info));
    R_UNLESS(!info.directory && info.size==size,Invalid);
    return usb->Check(generation);
}
}
