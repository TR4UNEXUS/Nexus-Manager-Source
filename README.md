# Nexus Manager

Nexus Manager is the Switch app for managing games across SD and USB storage. It provides game installation and moves, USB library import and repair, a file manager, network installation over SMB/NFS, and app updates.

This repository contains the 0.2.98 application source, assets, dependencies, build scripts and tests. Switch versions through 0.2.98 check the [original feed](https://github.com/TechRepairs4U/Nexus-Manager/releases/latest). Later builds check [TR4UNEXUS/Nexus-Manager](https://github.com/TR4UNEXUS/Nexus-Manager/releases). The first update after 0.2.98 will be offered on both feeds so existing users can switch automatically.

## Changes in 0.2.98

- Direct Play finds more NSZ and XCZ games when scanning USB, SMB and NFS folders. Choose Convert and link to save a playable copy beside the original. Network folders need write access and space for both files.
- Improved reading of compressed games and handling of short network reads.
- Game names with symbols such as ™ and ®, accents and non-Latin text display more reliably. File names stay unchanged.
- Selecting the same game again can repair a missing USB link. Manager leaves conflicting links alone and protects good backups if the game list is incomplete.
- Manager gives busy Switch services more time to respond before adding games to HOME.

## Changes in 0.2.96

- USB imports wait briefly when the game list is in use and check that the files are unchanged before continuing.
- Manager retries brief USB read failures while the same drive is connected.
- Direct Play checks a link that appeared during setup before it can be reused. Conflicting links stay untouched.
- Installs give HOME more time to respond when it is busy.
- Reporting status explains why uploads are waiting. A damaged report no longer holds up the rest.
- Reports identify startup modules, Xenosphere and SwitchU more accurately and give clearer details about failed installs and deletions.

## Changes in 0.2.95

- Import from PC now works with all seven Nexus HATS NX6 editions.
- The import screen now shows the correct supported versions. NX1 through NX5.1 are still supported.

## Changes in 0.2.94

- Works with Scan on PC in Nexus Manager for PC 0.1.53. You can link one game or a whole SMB or NFS folder to HOME.
- For large rebuilt games linked to microSD, your paired PC can do the full data check. The Switch checks the results against the server files and game details.
- The library refreshes once after the batch. If a file doesn’t match, you can check that game separately.
- Use the same folder on both devices and keep both apps open. Network play still requires the server to be online. This update needs testing on real consoles.

## Changes in 0.2.93

- Added an optional check for rebuilt network games, including some LZ4-compressed NSPs that worked from USB but failed to start over SMB. This change still needs testing on real consoles.
- Install Nexus HATS NX5.1 and restart. For your own trusted files, open Install games and enable both Allow modified game headers and Verify rebuilt network games. In Direct Play, choose SMB, save the link on microSD and link the game folder again.
- The first check can read the whole rebuilt game. The game stays on your server. Verification checks that the files match their contents list. It cannot confirm who made the package.
- Manager now recognises NX5.1 when importing your PC library.

## Changes in 0.2.92

- Network Direct Play now checks whether the microSD link can open the game before spending time reading the entire game file. If a rebuilt package has an unsupported header, Manager explains why it can’t create the link. Some rebuilt packages still won’t play over the network.
- An old HOME icon is less likely to block a new link. Network folders show when Manager is checking files.
- Direct Play now supports up to 1,024 packages per game, including the base game, updates and DLC.
- Error messages now point to the logs in /switch/nexusmanager/.

## Changes in 0.2.89

- Import your PC library on NX4 and NX5, including USB games and Direct Play links.
- Improved how Manager handles game names and other library text when sharing the library with a paired PC.
- Improved registration of completed game transfers and error handling for streamed installs.

Use the NRO from the homebrew menu or install the NSP to run Manager from HOME. For PC library imports, open the HOME version. If you use both versions, update both.

## Changes in 0.2.88

- Direct Play can find game information in rebuilt NSPs that use plain archive names. MicroSD links for network games now respect “Allow modified game headers” and check the content when a rebuilt header is accepted.
- Scanning an SMB or NFS folder shows which files were skipped and gives a reason for each one. For an LZ4-packed NSP, scan the NSP directly.
- Select an NSZ or XCZ on a writable SMB or NFS share to create an NSP or XCI beside it. Manager checks the copy and keeps the original.
- Package labels in the file browsers make it easier to see which format you have.

## Changes in 0.2.87

- Installing or importing DLC now keeps the game's launch version tied to the base game and its update. DLC with a higher version number no longer makes HOME ask for that version of the game.
- Deleting a USB game skips unrelated files and keeps files used by other games, including files listed in their USB maps.
- If damaged metadata makes file ownership uncertain, Manager can remove the selected game's registration and tells you how many files it kept. Saved progress is preserved.

## Changes in 0.2.86

Press B in a saved network folder to go back. At the top of the saved location, B returns you to the previous menu. Press Minus to leave the browser from any folder.

Going back through folders you just visited also works if the server goes offline. Leaving an SMB share releases the connection without waiting for the server to reply.

## Changes in 0.2.85

Open Direct Play and choose USB, microSD, SMB or NFS. Select a game folder to link the base game, updates and DLC to HOME together.

With Nexus HATS NX4, you can keep network links on microSD and play without a USB drive. HOME badges show the source and where the link is stored. You can refresh existing covers in Help & recovery.

Keep your server at a fixed IP address or reserve its address in your router. Use both the NX4 pack and the updated Manager for network play.

## Changes in 0.2.74

- Open Manager from HOME with the USB drive connected. Manager saves a library index on the drive and adds new games and Direct Play links on later launches. It also backs up available tickets for recovery on the same Switch.
- To use the drive on another Switch, open **Install games → Import shared USB library**. The second Switch checks the games and its permissions before adding them to HOME. A game with a device-specific ticket needs permission on that Switch.
- USB installs can use a matching ticket already installed on the Switch when the package is missing its certificate. The **Allow modified game headers** option is available in Install games. Manager still checks the game data.
- Larger USB mods are supported when the USB firmware supports the larger mod index.

## Changes in 0.2.73

When a paired PC sends a game, the Switch shows its name, transfer speed and progress. With desktop Manager 0.1.40, you can also see which file is transferring in a queue, such as file 2 of 50. Direct Play shows when Manager is checking a file already on USB and when it has finished.

In Save backups, select a game and player to view the files inside the save and their sizes. You can back up and restore saves from the Switch or a paired computer.

## Changes in 0.2.70

Direct Play can receive the next part of a Wi-Fi transfer while writing the previous part to USB. Manager also recognises all three Nexus HATS NX3 packs when importing a PC library. If a trimmed XCI already copied to USB failed to appear on HOME, update to NX3, restart through Hekate, then open Install Games → Direct NSP Link and link its folder again.

## Changes in 0.2.69

Fixed an error that stopped some trimmed XCI games from installing or opening in Direct Play. Manager now reads these files as they are and still checks that all the game data fits inside the image. Pair with Nexus Manager for PC 0.1.35 for Direct Play over Wi-Fi.

## Changes in 0.2.68

Pair with Nexus Manager for PC 0.1.34 to identify sysmodules and browse the contents folders on SD or USB. This version also fixes reading some complete XCZ packages and adds more options for managing games and files over Wi-Fi.

Help building, testing and improving Nexus is welcome. Private report service settings are configured separately for deployment.

## Getting started

- [Build instructions](BUILDING.md)
- [Contributing](CONTRIBUTING.md) - help building the app, testing it and improving the interface is welcome.
- [App downloads](https://github.com/TechRepairs4U/Nexus-Manager/releases)
- [Nexus Atmosphere source](https://github.com/TR4UNEXUS/Nexus-Atmosphere)
- [USB firmware integration](https://github.com/TR4UNEXUS/Nexus-USB-Firmware)

The application is in `app/`. Most Nexus features are under `app/sphaira/source/nexus`; the interface is under `app/sphaira/source/ui`. Host tests are in `app/tests`. SDK source is under `dependencies/`; compiled SDK libraries are generated locally. Generic catalogue-signing and report-receiver tools are in `app/tools/repair-catalog` and `app/tools/report-server`.

USB features require matching Nexus firmware. Manager uses the shared firmware service so two raw USB drivers do not try to own the same drive. The updater uses the existing Manager release repository; this repository is for development.

## Support Nexus

If Nexus has been useful to you, consider [buying me a coffee](https://www.buymeacoffee.com/TechRepairs4u). Your support gives me more time to build new features and test fixes. Thanks for supporting my work!

<a href="https://www.buymeacoffee.com/TechRepairs4u"><img src="https://cdn.buymeacoffee.com/buttons/v2/default-yellow.png" alt="Buy Me a Coffee" width="217" height="60"></a>

## Credits and licence

Nexus Manager is based on Sphaira and retains its GPL licence and dependency notices. Read [the source attribution](app/ATTRIBUTION.md), [LICENSE](LICENSE) and [dependency revisions](app/DEPENDENCIES.json). Source names inherited from upstream are kept where they are part of the implementation.
