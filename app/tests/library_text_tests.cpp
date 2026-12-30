// SPDX-License-Identifier: GPL-3.0-or-later
#include "nexus/library_text.hpp"
#include "nexus/shared_library_format.hpp"
#include <cassert>
#include <iostream>

int main() {
    using namespace nexus::librarytext;
    const std::string prefix = "Café™ ";
    const std::string mixed = prefix + "\x96" + " 東京 🎮";
    const std::string clean = "Café™ – 東京 🎮";
    assert(!Exact(mixed) && Display(mixed) == clean);
    assert(Exact(clean) && Display(clean) == clean);
    assert(Display("Just Dance\xAE\x92s") == "Just Dance®’s");
    assert(Display("A\tB\r\nC\x7f") == "A B  C ");
    assert(Display("\x81") == "\xef\xbf\xbd");
    assert(Exact("/switch/日本語/A – B.nro"));
    assert(!Exact("/switch/bad\x96.nro") && !Exact("/Games/A\tB/test.nsp"));
    for (unsigned b = 0; b <= 255; ++b) {
        auto name = Display("🎮" + std::string(1,static_cast<char>(b)) + "東京");
        assert(Exact(name) && Display(name) == name && name.starts_with("🎮") && name.ends_with("東京"));
    }
    // All Unicode scalar values that can appear in display labels, including
    // supplementary planes. Control bytes and separators have their own rules.
    std::size_t checked=0;
    for(unsigned cp=0;cp<=0x10ffff;++cp){
        if(cp>=0xd800&&cp<=0xdfff)continue;
        std::string v;
        if(cp<128)v+=char(cp);
        else{
            if(cp>=0x10000)v+=char(0xf0|(cp>>18));
            if(cp>=0x800)v+=char((cp>=0x10000?0x80:0xe0)|((cp>>12)&63));
            v+=char((cp>=0x800?0x80:0xc0)|((cp>>6)&63));
            v+=char(0x80|(cp&63));
        }
        assert(nexus::files::Utf8(v));
        if(cp<32||cp==127){assert(Display(v)==" ");continue;}
        assert(Display(v)==v && Exact(v));
        for(size_t n=0;n<v.size();++n)assert(Prefix(v,n).empty());
        assert(Prefix(v,v.size())==v);
        if(cp>=128 || std::string_view("\\/:*?\"<>|").find(v)==std::string_view::npos)
            assert(nexus::files::Canonical("/Games/A"+v+"B.nsp"));
        ++checked;
    }
    assert(checked==0x110000-2048-33);
    for(auto bad:{"\xc0\xaf","\xe2\x84","\xed\xa0\x80","\xf4\x90\x80\x80","\xf0\x80\x80\xaf"})
        assert(!Exact(bad)&&!nexus::files::Canonical(std::string("/Games/")+bad+".nsp"));
    assert(Display("東京 \x99 \xae © 🎮 العربية")== "東京 ™ ® © 🎮 العربية");
    std::cout<<checked<<" Unicode scalars preserved with complete prefixes.\n";
    const std::string head = "NXLIB1\nG\t0100000000100000\t2\t";
    nexus::sharedlibrary::Games games;
    assert(!nexus::sharedlibrary::Parse(head + mixed + "\n",games));
    games.clear();
    assert(nexus::sharedlibrary::Parse(head + Display(mixed) + "\n",games));
    assert(games.size() == 1 && games.at(0x0100000000100000ULL).name == clean);
    std::cout << "Mixed names, exact paths, all 256 byte values and automatic USB library round trip passed.\n";
}
