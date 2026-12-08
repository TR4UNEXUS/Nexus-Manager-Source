// SPDX-License-Identifier: MIT
#pragma once
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cmath>
#include <string_view>

namespace nexus_badge {
inline constexpr std::uint8_t SourceCapability=0x40;
// Values are written to the HOME icon cache. 1–3 are the original USB badges.
enum class Style : unsigned {
    UsbGame=3, DirectUsb, SmbSd, SmbUsb, NfsSd, NfsUsb, SdSourceUsb
};
inline constexpr std::string_view Label(Style style) {
    switch(style) {
        case Style::DirectUsb:return "USB";
        case Style::SmbSd:return "SMB / SD";
        case Style::SmbUsb:return "SMB / USB";
        case Style::NfsSd:return "NFS / SD";
        case Style::NfsUsb:return "NFS / USB";
        case Style::SdSourceUsb:return "SD / USB";
        default:return {};
    }
}
inline constexpr std::array<std::uint8_t,7> Letter(char c) {
    switch(c) {
        case 'B':return {30,17,17,30,17,17,30};
        case 'D':return {30,17,17,17,17,17,30};
        case 'F':return {31,16,16,30,16,16,16};
        case 'M':return {17,27,21,21,17,17,17};
        case 'N':return {17,25,25,21,19,19,17};
        case 'S':return {15,16,16,14,1,1,30};
        case 'U':return {17,17,17,17,17,17,14};
        case '/':return {1,1,2,4,8,16,16};
        default:return {};
    }
}
// All coordinates use the 256-pixel cover; sample at the actual HOME resolution.
inline bool PaintDirectPlay(std::uint8_t* rgba,std::size_t bytes,unsigned size,Style style) {
    const auto label=Label(style);
    if(label.empty() || !rgba || (size!=256 && size!=174) || bytes!=size*size*4)return false;
    const std::array<float,3> accent=style==Style::SmbSd || style==Style::SmbUsb
        ? std::array<float,3>{105,198,255} : style==Style::NfsSd || style==Style::NfsUsb
        ? std::array<float,3>{192,157,255} : std::array<float,3>{100,234,198};
    constexpr float cell=2.85f, top=208, bottom=248, right=248;
    const float left=right-37-cell*6*label.size();
    const float mid=(top+bottom)/2;
    for(unsigned y=unsigned(top*size/256);y<(bottom*size+255)/256 && y<size;y++) {
        for(unsigned x=unsigned(left*size/256);x<(right*size+255)/256 && x<size;x++) {
            auto* pixel=rgba+4*(y*size+x);
            float sum[3]{};
            for(float dy:{.25f,.75f})for(float dx:{.25f,.75f}) {
                const float u=(x+dx)*256/size,v=(y+dy)*256/size;
                const float qx=std::max(std::max(left+8-u,u-right+8),0.f);
                const float qy=std::max(std::max(top+8-v,v-bottom+8),0.f);
                const float corner=qx*qx+qy*qy;
                const bool inside=corner<=64 && u>=left && v>=top && u<right && v<bottom;
                const float symbol=u-left-10;
                const bool play=symbol>=0 && symbol<13 && std::abs(v-mid)<(13-symbol)*.73f;
                const float tx=(u-left-29)/cell, ty=(v-mid)/cell+3.5f;
                bool ink=false;
                if(tx>=0 && ty>=0 && ty<7 && tx<label.size()*6) {
                    const auto col=unsigned(tx)%6;
                    ink=col<5 && (Letter(label[unsigned(tx)/6])[unsigned(ty)] & (16u>>col));
                }
                for(unsigned k=0;k<3;k++)sum[k]+=!inside?pixel[k]:ink?248.f:
                    (play || corner>38.f)?accent[k]:.94f*(k==0?12:k==1?20:37)+.06f*pixel[k];
            }
            for(unsigned k=0;k<3;k++)pixel[k]=std::uint8_t(sum[k]*.25f+.5f);
        }
    }
    return true;
}
}
