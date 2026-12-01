// SPDX-License-Identifier: GPL-3.0-or-later
// Shared surfaces use the same palette as Nexus Manager for PC.
#pragma once
#include "ui/nvg_util.hpp"
namespace sphaira::ui::violet {
inline NVGcolor Accent(){return nvgRGB(114,199,255);}
inline NVGcolor Lilac(){return nvgRGB(185,151,255);}
inline NVGcolor Surface(){return nvgRGB(20,27,44);}
inline NVGcolor Selected(){return nvgRGB(41,69,109);}
inline NVGcolor Line(){return nvgRGB(51,64,92);}
inline void Shape(NVGcontext* vg,const Vec4& r,float radius=16){
    nvgBeginPath(vg);nvgRoundedRect(vg,r.x,r.y,r.w,r.h,radius);
}
inline void Card(NVGcontext* vg,const Vec4& r,bool selected,bool compact=false){
    nvgSave(vg);
    Shape(vg,r,compact?9:12);
    if(selected)nvgFillPaint(vg,nvgLinearGradient(vg,r.x,r.y,r.x+r.w,r.y,Selected(),nvgRGB(51,42,89)));
    else nvgFillColor(vg,Surface());
    nvgFill(vg);
    nvgStrokeColor(vg,selected?Accent():Line());nvgStrokeWidth(vg,selected?2:1);nvgStroke(vg);
    nvgRestore(vg);
}
}
