// SPDX-License-Identifier: GPL-3.0-or-later
#include "nexus/paired_cleanup.hpp"
#include "nexus/direct_upload.hpp"
#include "nexus/game_cleanup.hpp"
#include "nexus/transfer.hpp"
#include "defines.hpp"
#include <algorithm>
#include <mutex>
#include <map>
#include <cstdio>

namespace nexus::pairedcleanup {
namespace {
using namespace sphaira::nexusapp;
constexpr size_t Limit=8*1024*1024, MaxRows=65536;
std::mutex guard;
struct Review {
    std::string id,listing;
    std::vector<CleanupItem> items;
};
Review current;
std::vector<CleanupItem> pending;
std::string active,receipt_id,receipt;
bool Token(std::string_view s){return s.size()==32&&s.find_first_not_of("0123456789abcdef")==s.npos;}
std::string Safe(std::string s){for(char& c:s)if(static_cast<unsigned char>(c)<32||c==127)c=' ';return s;}
std::string Hex(const void* data,size_t n){
    constexpr char digits[]="0123456789abcdef";
    const auto* p=static_cast<const u8*>(data);std::string s;
    for(size_t i=0;i<n;++i){s+=digits[p[i]>>4];s+=digits[p[i]&15];}return s;
}
std::string Code(Result rc){char s[16];snprintf(s,sizeof(s),"0x%08X",unsigned(rc));return s;}
const char* Volume(const CleanupItem& i){
    return i.kind==CleanupKind::Ticket?"Tickets":i.target==Target::Sd?"SD":i.target==Target::Usb?"USB":"NAND";
}
Result Scan(sphaira::ui::ProgressBox* p,const std::string& id,Review& result){
    result.id=id;result.listing="NXCLEAN1\t"+id+"\n";
    for(const auto scope:{"SD","USB","NAND","Tickets"}){
        const std::string_view tag=scope;CleanupScan section;
        R_TRY(p->ShouldExitResult());
        auto rc=tag=="Tickets"?ScanUnusedTickets(p,section):ScanUnlinkedContent(p,tag=="SD"?Target::Sd:tag=="USB"?Target::Usb:Target::Internal,section);
        R_TRY(p->ShouldExitResult());
        result.listing+="S\t"+std::string(tag)+"\t"+(rc?Code(rc):"OK")+"\n";
        if(R_FAILED(rc))continue;
        for(auto& item:section.items){
            const auto rid=Hex(&item.content,16);
            char title[17];snprintf(title,sizeof(title),"%016llx",static_cast<unsigned long long>(item.application));
            auto line="I\t"+std::string(Volume(item))+"\t"+rid+"\t"+(tag=="Tickets"?rid.substr(0,16):std::string(title))+"\t"+std::to_string(item.bytes)+"\t"+Safe(item.name)+"\n";
            R_UNLESS(result.items.size()<MaxRows&&result.listing.size()+line.size()<Limit-256,Invalid);
            result.listing+=line;item.reason.clear();result.items.push_back(std::move(item));
        }
    }
    return 0;
}
}
void Reset(){std::scoped_lock lock(guard);current={};pending.clear();active.clear();receipt_id.clear();receipt.clear();}
bool Request(std::string_view op,std::string_view path,u64 size,const wifi::Read& read,const wifi::Send& send){
    if(op=="CLEANLIST"||op=="CLEANRESULT"){
        std::string data;
        {std::scoped_lock lock(guard);
            if(size||!Token(path))return false;
            if(op=="CLEANLIST"&&current.id==path)data=current.listing;
            if(op=="CLEANRESULT"&&receipt_id==path)data=receipt;
        }
        if(data.empty())return false;
        auto h="DATA "+std::to_string(data.size())+"\n";return send(h.data(),h.size())&&send(data.data(),data.size());
    }
    if(op=="CLEANSCAN"){
        if(size||!Token(path))return false;
        {std::scoped_lock lock(guard);
            if(!directupload::links.Start(path,{std::string(path),0,0,false,false,false,false,true,false}))return false;
            current={};pending.clear();active=path;
        }
        return send("ACCEPTED\n",9);
    }
    if(op!="CLEANAPPLY"||path.size()!=65||path[32]!='|'||!Token(path.substr(0,32))||!Token(path.substr(33))||!size||size>(MaxRows+7)/8)return false;
    const auto id=path.substr(0,32),revision=path.substr(33);
    {
        std::scoped_lock lock(guard);
        if(current.id!=revision||size!=(current.items.size()+7)/8)return false;
    }
    if(!send("READY\n",6))return false;
    std::vector<u8> bits(size);
    for(size_t off=0;off<bits.size();){int n=read(bits.data()+off,bits.size()-off);if(n<=0||size_t(n)>bits.size()-off)return false;off+=n;}
    {
        std::scoped_lock lock(guard);
        if(current.id!=revision||size!=(current.items.size()+7)/8)return false;
        std::vector<CleanupItem> selected;
        for(size_t i=0;i<bits.size()*8;++i)if(bits[i/8]&(1u<<(i%8))){
            if(i>=current.items.size())return false;
            selected.push_back(current.items[i]);
        }
        if(selected.empty()||!directupload::links.Start(id,{std::string(id),0,0,false,false,false,false,false,true}))return false;
        active=id;current={};pending=std::move(selected);receipt_id.clear();receipt.clear();
    }
    return send("ACCEPTED\n",9);
}
Result Run(sphaira::ui::ProgressBox* p,const std::string& id,bool scan,std::string& detail){
    detail="The cleanup session changed. Reconnect and scan again.";
    if(scan){
        Review review;R_TRY(Scan(p,id,review));
        std::scoped_lock lock(guard);R_UNLESS(active==id,Unavailable);current=std::move(review);return 0;
    }
    std::vector<CleanupItem> selection;
    {std::scoped_lock lock(guard);R_UNLESS(active==id&&!pending.empty(),Invalid);selection=std::move(pending);}
    size_t removed{},skipped{},failed{};u64 bytes{};bool restart=false;
    std::string issues;
    bool stopped=false;
    for(const auto target:{Target::Sd,Target::Usb,Target::Internal}){
        for(bool tickets:{false,true}){
            std::vector<CleanupItem> group;
            for(const auto& item:selection)if(item.target==target&&(item.kind==CleanupKind::Ticket)==tickets)group.push_back(item);
            if(group.empty())continue;
            {std::scoped_lock lock(guard);R_UNLESS(active==id,Unavailable);}
            if(stopped||R_FAILED(p->ShouldExitResult())){stopped=true;skipped+=group.size();continue;}
            CleanupScan now;
            Result rc=p->ShouldExitResult();
            if(R_SUCCEEDED(rc))rc=tickets?ScanUnusedTickets(p,now):ScanUnlinkedContent(p,target,now);
            if(R_FAILED(rc)){skipped+=group.size();issues+=" "+std::string(Volume(group.front()))+" check "+Code(rc)+".";continue;}
            std::map<std::string,const CleanupItem*> by_id;
            for(const auto& item:now.items)by_id.emplace(Hex(&item.content,16),&item);
            std::vector<CleanupItem> eligible;
            for(const auto& item:group){
                auto it=by_id.find(Hex(&item.content,16));
                if(it!=by_id.end()&&it->second->generation==item.generation&&it->second->bytes==item.bytes&&it->second->application==item.application)eligible.push_back(item);
                else ++skipped;
            }
            if(eligible.empty())continue;
            CleanupBatchPlan plan;CleanupBatchReport report;
            rc=PreviewCleanupBatch(p,eligible,plan);
            if(R_FAILED(rc)||!plan.ready){skipped+=eligible.size();continue;}
            rc=ApplyCleanupBatch(p,plan,report);
            removed+=report.removed;bytes+=report.bytes;restart|=report.restart;
            skipped+=report.skipped;failed+=report.failed;
            const auto accounted=report.removed+report.skipped+report.failed;
            if(accounted<eligible.size())skipped+=eligible.size()-accounted;
            if(R_FAILED(rc)){stopped=true;issues+=" "+std::string(Volume(group.front()))+" cleanup "+Code(rc)+"."; }
        }
    }
    detail="Removed "+std::to_string(removed)+" of "+std::to_string(selection.size())+" items ("+std::to_string(bytes)+" confirmed bytes).";
    if(skipped)detail+=" Skipped or unprocessed: "+std::to_string(skipped)+".";
    if(failed)detail+=" Could not finish: "+std::to_string(failed)+".";
    if(restart)detail+=" Fully restart the Switch before using USB games.";
    detail+=issues;
    std::scoped_lock lock(guard);R_UNLESS(active==id,Unavailable);receipt_id=id;receipt=detail;return 0;
}
}

