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
    const std::string head = "NXLIB1\nG\t0100000000100000\t2\t";
    nexus::sharedlibrary::Games games;
    assert(!nexus::sharedlibrary::Parse(head + mixed + "\n",games));
    games.clear();
    assert(nexus::sharedlibrary::Parse(head + Display(mixed) + "\n",games));
    assert(games.size() == 1 && games.at(0x0100000000100000ULL).name == clean);
    std::cout << "Mixed names, exact paths, all 256 byte values and automatic USB library round trip passed.\n";
}
