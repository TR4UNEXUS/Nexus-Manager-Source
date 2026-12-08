// SPDX-License-Identifier: GPL-3.0-or-later
// Original Nexus menu pictograms. Unit canvas: 96 x 96.
// One geometry definition feeds NanoVG and the host SVG preview.
#pragma once
#include <initializer_list>
namespace sphaira::ui::nexusview {
enum class MenuIcon { Installed, Sd, Usb, Cleanup, Homebrew, Mods, Folder,
                      HomeLibrary, HomeInstall, FileManager, More,
                      MorePc, MoreCartridge, MoreSave, MoreHelp, DirectPlay };
struct Point { float x,y; };
template<class Painter> void PaintIcon(Painter& p,MenuIcon icon) {
    switch(icon) {
    case MenuIcon::DirectPlay:
        p.Circle(48,48,37);
        p.Path({{39,29},{65,48},{39,67}},true);
        break;
    case MenuIcon::MorePc:
        p.Path({{54,60},{8,60},{8,16},{68,16},{68,35}},false);
        p.Path({{36,60},{36,76}},false);
        p.Path({{20,76},{51,76}},false);
        p.Rect(60,40,28,44,6);
        break;
    case MenuIcon::MoreCartridge:
        // Distinct game-card shape, recessed game label and contact row.
        p.Path({{29,10},{64,10},{76,22},{76,83},{20,83},{20,19}},true);
        p.Rect(28,26,40,30,4);
        p.Path({{35,40},{47,40}},false);
        p.Path({{41,34},{41,46}},false);
        p.Circle(57,37,2.5f);p.Circle(61,45,2.5f);
        for(int x:{30,39,48,57,66})p.Path({{float(x),67},{float(x),76}},false);
        break;
    case MenuIcon::MoreSave:
        // Save disk with a second copy behind it and a completed check badge.
        p.Path({{27,10},{73,10},{86,23},{86,69}},false);
        p.Path({{15,20},{60,20},{74,34},{74,60}},false);
        p.Path({{74,82},{15,82},{15,20}},false);
        p.Rect(27,20,27,22,2);
        p.Path({{46,25},{46,36}},false);
        p.Path({{26,81},{26,56},{57,56},{57,64}},false);
        p.Circle(72,74,16);
        p.Path({{64,74},{70,80},{81,68}},false);
        break;
    case MenuIcon::MoreHelp:
        // Lifebuoy: help and recovery with four clear grip sections.
        p.Circle(48,48,35);p.Circle(48,48,18);
        p.Path({{24,23},{35,35}},false);
        p.Path({{33,17},{41,31}},false);
        p.Path({{63,17},{55,31}},false);
        p.Path({{72,23},{61,35}},false);
        p.Path({{72,73},{61,61}},false);
        p.Path({{63,79},{55,65}},false);
        p.Path({{33,79},{41,65}},false);
        p.Path({{24,73},{35,61}},false);
        break;
    case MenuIcon::HomeLibrary:
        p.Rect(12,16,48,64,8);
        p.Path({{72,24},{80,24},{80,76},{72,76}},false);
        p.Path({{24,32},{48,32}},false);
        p.Path({{28,44},{46,54},{28,64}},true);
        break;
    case MenuIcon::HomeInstall:
        p.Path({{48,12},{48,58}},false);
        p.Path({{30,40},{48,58},{66,40}},false);
        p.Path({{12,60},{12,80},{84,80},{84,60}},false);
        break;
    case MenuIcon::FileManager:
        p.Path({{12,33},{12,24},{32,24},{41,32},{77,32},{77,40}},false);
        p.Path({{12,40},{85,40},{75,76},{12,76}},true);
        break;
    case MenuIcon::More:
        for(int x:{16,54})for(int y:{16,54})p.Rect(x,y,26,26,5);
        break;
    case MenuIcon::Folder:
        p.Path({{12,40},{12,23},{38,23},{48,33},{80,33},{80,40}},false);
        p.Path({{12,40},{86,40},{78,78},{18,78}},true);
        break;
    case MenuIcon::Mods:
        // Layered game data and sliders: optional, reviewed customisations.
        p.Path({{12,25},{48,10},{84,25},{48,40}},true);
        p.Path({{12,36},{48,51},{84,36}},false);
        p.Path({{12,48},{48,63},{84,48}},false);
        p.Path({{18,74},{78,74}},false);
        p.Rect(31,68,8,12,3);
        p.Path({{18,88},{78,88}},false);
        p.Rect(60,82,8,12,3);
        break;
    case MenuIcon::Homebrew:
        // Handheld game screen with play arrow: launch, not install.
        p.Rect(10,18,76,62,12);
        p.Rect(29,28,38,37,5);
        p.Path({{43,36},{56,46},{43,56}},true);
        p.Path({{15,46},{25,46}},false);
        p.Path({{20,41},{20,51}},false);
        p.Circle(75,41,2);p.Circle(75,52,2);
        p.Path({{40,73},{55,73}},false);
        break;
    case MenuIcon::Installed:
        // A library of game cases, with a controller on the front case.
        p.Path({{25,12},{72,12},{78,18}},false);
        p.Path({{17,21},{66,21},{74,29}},false);
        p.Rect(13,30,70,54,10);
        p.Path({{24,57},{40,57}},false);
        p.Path({{32,49},{32,65}},false);
        p.Circle(59,53,3);
        p.Circle(70,63,3);
        p.Path({{42,74},{54,74}},false);
        break;
    case MenuIcon::Sd:
        // Clipped SD-card shoulder and four contact fingers.
        p.Path({{34,11},{72,11},{79,18},{79,84},{18,84},{18,30}},true);
        p.Rect(29,49,39,24,4);
        for(int x:{40,49,58,67})p.Path({{float(x),19},{float(x),35}},false);
        p.Path({{24,29},{24,40}},false);
        break;
    case MenuIcon::Usb:
        // USB-A flash drive with trident on its body.
        p.Rect(32,10,32,23,3);
        p.Rect(23,32,50,53,9);
        p.Path({{42,16},{42,24}},false);
        p.Path({{54,16},{54,24}},false);
        p.Path({{48,71},{48,44}},false);
        p.Path({{43,49},{48,44},{53,49}},false);
        p.Path({{48,64},{38,57},{38,52}},false);
        p.Circle(38,50,2);
        p.Path({{48,59},{58,53},{58,49}},false);
        p.Rect(56,44,4,4,0);
        p.Circle(48,73,3);
        break;
    case MenuIcon::Cleanup:
        // Broom + sparkle: reviewed unfinished files, not a format command.
        p.Path({{49,47},{74,17},{80,22},{56,52}},true);
        p.Path({{29,43},{61,61},{43,83},{13,65}},true);
        p.Path({{24,66},{35,53}},false);
        p.Path({{34,72},{44,59}},false);
        p.Path({{43,77},{52,65}},false);
        p.Path({{24,12},{27,22},{37,25},{27,28},{24,38},{21,28},{11,25},{21,22}},true);
        p.Path({{78,57},{78,71}},false);
        p.Path({{71,64},{85,64}},false);
        break;
    }
}
}
