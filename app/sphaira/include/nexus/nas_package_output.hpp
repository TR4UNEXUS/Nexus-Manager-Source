// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "nexus/file_manager_core.hpp"
#include "nexus/nx_Client.hpp"
#include <cerrno>
#include <cstdio>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

namespace nexus {
class NasPackageOutput {
    std::string mount, destination, temporary;
    bool nfs;
    std::string& detail;
    int fd{-1};
    uint64_t total{}, written{};
    Sha256Context hash{};
    Result Fail(const char* operation) {
        const int error=errno;
        detail=std::string(operation)+" ("+std::to_string(error)+")";
        if(error==ENOSPC)detail+="\n"+std::string("Free up space on the server and try again."_nx);
        if(error==EACCES || error==EROFS || error==EPERM)detail+="\n"+std::string("This share needs write permission."_nx);
        return MAKERESULT(Module_Libnx,LibnxError_IoError);
    }
public:
    NasPackageOutput(const std::string& root,const std::string& path,bool use_nfs,std::string& why):
        mount(root),destination(root+path.substr(1)),nfs(use_nfs),detail(why) {}
    ~NasPackageOutput(){if(fd>=0)close(fd);if(!temporary.empty())unlink(temporary.c_str());}
    Result Begin(uint64_t size) {
        if(mount.empty() || mount.back()!='/' || !size)return Invalid;
        struct stat st{};
        if(!lstat(destination.c_str(),&st)){detail="A file with the converted name already exists. Select it in Direct Play or choose a different folder."_nx;return Invalid;}
        if(errno!=ENOENT)return Fail("Could not check the destination on the NAS."_nx);
        struct statvfs space{};
        if(!statvfs(mount.c_str(),&space)){
            const uint64_t unit=space.f_frsize?space.f_frsize:space.f_bsize;
            if(unit && space.f_bavail<(size-1)/unit+1){errno=ENOSPC;return Fail("The NAS has too little free space for the converted file."_nx);}
        }
        u64 nonce{};randomGet(&nonce,sizeof(nonce));
        char leaf[48];std::snprintf(leaf,sizeof(leaf),".nexus-%016llx.part",(unsigned long long)nonce);
        auto stage=destination.substr(0,destination.rfind('/')+1)+leaf;
        fd=open(stage.c_str(),O_CREAT|O_EXCL|O_RDWR,0666);
        if(fd<0)return Fail("Could not create a temporary file on the NAS."_nx);
        temporary=stage;total=size;sha256ContextCreate(&hash);return 0;
    }
    Result Append(const void* data,size_t n) {
        if(n>total-written)return Invalid;
        const auto* bytes=static_cast<const u8*>(data);
        for(size_t off=0;off<n;){
            const auto count=write(fd,bytes+off,n-off);
            if(count<=0){if(count<0 && errno==EINTR)continue;return Fail("Could not finish writing to the NAS."_nx);}
            off+=count;
        }
        sha256ContextUpdate(&hash,data,n);written+=n;return 0;
    }
    template<class Check,class Progress> Result Publish(Check check,Progress progress) {
        if(written!=total)return Invalid;
        if(fsync(fd) || lseek(fd,0,SEEK_SET)<0)return Fail("Could not flush the converted file on the NAS."_nx);
        std::vector<u8> buffer(256*1024);u8 expected[32],actual[32];
        sha256ContextGetHash(&hash,expected);sha256ContextCreate(&hash);
        for(uint64_t off=0;off<total;){
            R_TRY(check());
            auto got=read(fd,buffer.data(),std::min<uint64_t>(buffer.size(),total-off));
            if(got<=0){if(got<0 && errno==EINTR)continue;return Fail("Could not verify the converted file on the NAS."_nx);}
            sha256ContextUpdate(&hash,buffer.data(),got);off+=got;progress(off,total);
        }
        sha256ContextGetHash(&hash,actual);
        if(std::memcmp(expected,actual,sizeof(actual))){detail="The converted file failed its read-back check."_nx;return Invalid;}
        const int closed=close(fd);fd=-1;if(closed)return Fail("Could not close the converted file on the NAS."_nx);
        R_TRY(check());
        // NFS LINK and libsmb2's rename with ReplaceIfExists=0 both reject a competing destination.
        const int result=nfs?link(temporary.c_str(),destination.c_str()):std::rename(temporary.c_str(),destination.c_str());
        if(result)return Fail("Could not publish the converted file. Check write permissions and the destination name."_nx);
        if(!nfs)temporary.clear();
        return 0;
    }
};
}
