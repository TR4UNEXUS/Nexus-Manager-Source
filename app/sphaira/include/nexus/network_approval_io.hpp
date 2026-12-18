// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "network_approval.hpp"
#include <cerrno>
#include <cstdio>
#include <string>
#include <sys/stat.h>
namespace nexus::sdnet {
inline std::string ReceiptName(const nexus_sdnet::Member& m){
    char path[160];
    nexus_sdnet::ApprovalPath(path,m);
    return std::string("sdmc:")+path;
}
inline bool ReadApproval(const nexus_sdnet::Member& m,const void* hdr,const void* expected=nullptr){
    std::FILE* f=std::fopen(ReceiptName(m).c_str(),"rb");
    if(!f)return false;
    nexus_sdnet::Approval p{};
    bool ok=std::fread(&p,1,sizeof(p),f)==sizeof(p) && std::fgetc(f)==EOF && !std::ferror(f);
    return std::fclose(f)==0 && ok && nexus_sdnet::Matches(p,m,hdr,expected);
}
inline bool SaveApproval(const nexus_sdnet::Member& m,const void* header_hash,const void* digest,const void* expected){
    nexus_sdnet::Approval p{};
    if(!expected)return false;
    std::memcpy(p.magic,"NXVER01",8);
    p.member=m;
    std::memcpy(p.digest,digest,32);
    std::memcpy(p.header,header_hash,32);
    if(!nexus_sdnet::Matches(p,m,header_hash,expected))return false;
    if(ReadApproval(m,header_hash,expected))return true;
    const auto path=ReceiptName(m);
    const auto parent=path.substr(0,path.rfind('/'));
    for(const char* dir:{"sdmc:/config","sdmc:/config/nexusmanager",parent.c_str()})
        if(::mkdir(dir,0777)!=0 && errno!=EEXIST)return false;
    // This small local file is published only after all its bytes are durable.
    // Never delete a prior receipt or a game when a write or rename fails.
    const auto tmp=path+".tmp";
    auto* f=std::fopen(tmp.c_str(),"wb");
    if(!f)return false;
    bool ok=std::fwrite(&p,1,sizeof(p),f)==sizeof(p) && std::fflush(f)==0;
    if(std::fclose(f)!=0)ok=false;
    if(!ok || std::rename(tmp.c_str(),path.c_str())!=0){
        std::remove(tmp.c_str());
        return ReadApproval(m,header_hash,expected);
    }
    return ReadApproval(m,header_hash,expected);
}
}
