// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "nexus/direct_play_library.hpp"
#include <charconv>
#include <chrono>
#include <mutex>

namespace nexus::pcscan {
constexpr size_t MaxPlan=384*1024, Window=4096;
constexpr uint64_t Minimum=2*1024*1024;
using Digest=std::array<uint8_t,32>;
inline bool Hex(std::string_view text,size_t length){
    return text.size()==length && text.find_first_not_of("0123456789abcdefABCDEF")==text.npos;
}
inline bool Decode(std::string_view s,Digest& out){
    if(!Hex(s,64))return false;
    for(size_t i=0;i<32;i++)std::from_chars(s.data()+2*i,s.data()+2*i+2,out[i],16);
    return true;
}
inline bool Number(std::string_view s,uint64_t& value,int base=10){
    const auto parsed=std::from_chars(s.data(),s.data()+s.size(),value,base);
    return parsed.ec==std::errc{} && parsed.ptr==s.data()+s.size();
}
inline std::string_view Field(std::string_view& row,char sep='\t'){
    auto end=row.find(sep);
    if(end==row.npos)return {};
    auto f=row.substr(0,end);row.remove_prefix(end+1);return f;
}

// A paired PC may propose files only under the selected saved share.
// Never take mount settings, keys, offsets or registration records from this list.
struct Plan {
    std::string profile,folder,nonce;
    bool sd{};
    uint64_t app{};
    std::vector<files::Entry> parts;
    std::vector<Digest> fingerprints;
    std::map<std::string,size_t> aliases;
    bool Parse(std::string_view data){
        if(data.empty() || data.size()>MaxPlan || data.back()!='\n' || !parts.empty())return false;
        auto header=Field(data,'\n');
        profile=Field(header);folder=Field(header);
        auto id=Field(header);
        if(!Hex(profile,64) || !files::Canonical(folder) || !Hex(id,16) || !Number(id,app,16) ||
           !app || (header!="SD" && header!="USB"))return false;
        sd=header=="SD";
        std::set<std::string> paths;
        while(!data.empty()){
            if(parts.size()>=directplay::MaxPackages)return false;
            auto line=Field(data,'\n');
            uint64_t bytes{};
            Digest hash{};
            if(!Number(Field(line),bytes) || bytes<Window || bytes>files::MaxBytes ||
               !Decode(Field(line),hash) || line.empty() || line.front()=='/')return false;
            std::string path=folder;
            if(path!="/")path+='/';
            path+=line;
            if(!files::Canonical(path) || !paths.insert(path).second ||
               path.find("/.")!=path.npos || path.find("/$")!=path.npos)return false;
            const auto lower=files::Fold(path);
            if(!lower.ends_with(".nsp") && !lower.ends_with(".xci"))return false;
            parts.push_back({path,bytes});fingerprints.push_back(hash);
        }
        return !parts.empty();
    }
};

struct ResultPair {Digest whole{},sample{};};
// Single authenticated job. Only the request owner can consume the response.
// No transport mutex is held while either device reads storage.
class Mailbox {
    using Clock=std::chrono::steady_clock;
    std::mutex mutex;
    std::string owner,token,request;
    Clock::time_point last{};
    ResultPair reply{};
    bool ready{},cancelled{};
public:
    bool Begin(std::string_view job,std::string_view challenge,size_t index,uint64_t offset,uint64_t size,uint64_t sample){
        std::scoped_lock lock(mutex);
        if(!owner.empty() || !Hex(job,32) || !Hex(challenge,16) || size<Minimum || sample>size-Window)return false;
        owner=job;token=challenge;
        request="HASH "+token+" "+std::to_string(index)+" "+std::to_string(offset)+" "+std::to_string(size)+" "+std::to_string(sample);
        last=Clock::now();cancelled=ready=false;return true;
    }
    std::string Status(std::string_view job){
        std::scoped_lock lock(mutex);
        if(owner.empty() || job!=owner || ready || cancelled)return {};
        return request;
    }
    bool Answer(std::string_view line){
        std::scoped_lock lock(mutex);
        if(owner.empty() || Field(line,'|')!=owner || Field(line,'|')!=token)return false;
        if(line=="CANCEL"){cancelled=true;return true;}
        if(cancelled)return false;
        if(line=="WAIT"){last=Clock::now();return true;}
        ResultPair next;
        if(!Decode(Field(line,'|'),next.whole) || !Decode(line,next.sample))return false;
        if(ready)return reply.whole==next.whole && reply.sample==next.sample;
        reply=next;ready=true;return true;
    }
    int Poll(ResultPair& out){
        std::scoped_lock lock(mutex);
        if(owner.empty() || cancelled || Clock::now()-last>std::chrono::seconds(40))return -1;
        if(!ready)return 0;
        out=reply;return 1;
    }
    void End(){
        std::scoped_lock lock(mutex);
        owner.clear();token.clear();request.clear();reply={};ready=cancelled=false;
    }
    void Disconnect(){
        std::scoped_lock lock(mutex);cancelled=true;
    }
};
inline Mailbox mailbox;
}
