# LUNA frontend

This directory contains the game library, menus, storage support and launch
controls for [LUNA](https://github.com/dnunezx/LUNA) on PlayStation 2.
LUNA uses Neutrino or OPL for PS2 games and integrates PSXCore for PS1 games.

## Installation

Use the complete [LUNA release package](https://github.com/dnunezx/LUNA/releases)
so the frontend and runtime files match. For a Free McBoot card in slot 1,
copy the entire `APP_LUNA` directory to `mc0:/APP_LUNA` and configure Free
McBoot to launch `mc0:/APP_LUNA/luna.elf`.

The [main project guide](https://github.com/dnunezx/LUNA#readme) covers
supported storage, preparing game images, PS1 firmware, artwork and memory
cards. The frontend ships in the same checkout as LUNA. Run
`python tools/fetch-dependencies.py` from the repository root to fetch
the matching MMCE driver and runtime components.

## Storage and settings

The supplied [luna.yaml](examples/luna.yaml) selects the internal ATA drive
and sets the return path to the launcher on the first memory card. Keep
`luna.yaml` beside `luna.elf`. To select other devices, open
**Start → System Configuration → Storage** and choose **Apply changes & scan**.

On a USB or internal exFAT drive, use these directories.

| Directory | Contents |
| --- | --- |
| `/CD/` and `/DVD/` | PS2 ISO images |
| `/VCD/` | PS1 VCD images and BIN/CUE games |
| `/ART/` | Cover and disc artwork |
| `/CHT/` | Raw PS2RD cheat files named by game ID, such as `SLUS_203.12.cht` |
| `/VMC/` | PS2 virtual memory cards |
| `/LUNA/` | Library state, favorites and game settings |

When upgrading, back up your settings and memory cards first. LUNA reads its
own configuration directories. If you previously relied on a different
launcher's defaults or game overrides, review your storage selection, game
core and memory card assignments before launching a game.

## Game Options

Highlight a game and press **Triangle**. The available options depend on the
platform and selected game core.

- **Game Core** lets a PS2 game use the library default or select Neutrino
  or OPL for that game.
- **Compatibility** and **Video** show the settings for the selected core.
- **Memory Cards** lets you review which cards a game will use.
- **Cheats** lets you select PS2 codes. Choose **Reload file** after editing
  a cheat file. Turning cheats off keeps your selections.
- **Launch → PlayStation 2 Boot Logo** lets you inherit or override the
  library's logo setting.
- **Launch → Advanced Launch Settings** lists individual PS2 launch arguments.
  Entries marked **[Global]** come from the library settings. Press **Cross**
  to turn an entry on or off for the selected game. Changes save immediately.

## Credits and source attribution

Danny Nunez ([dnunezx](https://github.com/dnunezx)) maintains the LUNA
frontend. LUNA originated as a fork of [NHDDL](https://github.com/pcm720/nhddl)
by Ivan V ([pcm720](https://github.com/pcm720)). This repository contains
modified NHDDL source and retains the original Start and Select artwork.
The original source revision was `89141d470ea2e0a2f81ad485874869f057bca082`.

See the [Academic Free License 3.0](LICENSE), the individual source notices
and LUNA's [upstream credits](https://github.com/dnunezx/LUNA/blob/main/UPSTREAM.md).
Network play uses the UDPFS protocol supported by
[udpfsd](https://github.com/pcm720/udpfsd) by pcm720 and
[udpfs-server](https://github.com/rickgaiser/neutrino) by Maximus32.
