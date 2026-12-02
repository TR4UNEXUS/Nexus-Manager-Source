// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "nexus/paired_activity.hpp"
#include "ui/transfer_activity.hpp"

namespace sphaira::ui::transferui {
inline void DrawPaired(NVGcontext* vg,const Vec4& rect,const nexus::wifi::activity::File& file) {
    using nexus::wifi::activity::Phase;
    const float x=rect.x+36,w=rect.w-72,y=rect.y;
    const char* stage="";
    switch (file.phase) {
        case Phase::Preparing: stage="Preparing to receive"_nx; break;
        case Phase::Receiving: stage="Receiving from your PC"_nx; break;
        case Phase::Sending: stage="Sending to your PC"_nx; break;
        case Phase::Checking: stage="Checking the existing file on USB"_nx; break;
        case Phase::Finishing: stage="Finishing the file"_nx; break;
        case Phase::Complete: stage="File complete"_nx; break;
        case Phase::Interrupted: stage="Transfer stopped"_nx; break;
        case Phase::Idle: return;
    }
    nvgSave(vg);
    nvgIntersectScissor(vg,rect.x,rect.y,rect.w,rect.h);
    violet::Card(vg,rect,false);
    std::string heading=file.operation;
    if (file.queue.count) heading+="    |    "+std::string("File"_nx)+" "+file.queue.Label();
    Line(vg,x,y+37,w,22,heading);
    Line(vg,x,y+104,w,34,file.name);
    Line(vg,x,y+160,w,24,stage);
    const double fraction=file.size?double(file.bytes)/double(file.size):double(file.phase==Phase::Complete);
    Bar(vg,x,y+238,w-105,fraction);
    Line(vg,x+w-90,y+220,90,26,std::to_string(unsigned(fraction*100))+"%");
    std::string metrics=Amount(file.bytes)+" / "+Amount(file.size);
    if (file.phase==Phase::Receiving || file.phase==Phase::Sending || file.phase==Phase::Checking) {
        char speed[50]{};
        std::snprintf(speed,sizeof(speed),"%.1f MiB/s",file.rate.bytes_per_second/1048576.0);
        metrics+="    |    "+std::string(file.rate.sampled?speed:"Measuring speed..."_nx);
    }
    Line(vg,x,y+271,w,22,metrics);
    nvgRestore(vg);
}
}
