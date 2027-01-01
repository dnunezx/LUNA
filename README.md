<p align="center">
  <img src="assets/luna-poster.png" alt="LUNA logo" width="700">
  <br>
  <sub>LIMEN UMBRAE NEXUS ARCANUM</sub>
</p>

Built upon [NHDDL](https://github.com/pcm720/nhddl), it offers a different vision. Rooted in familiar foundations.

PS2 ISOs launch through custom integrations of [Neutrino](https://github.com/rickgaiser/neutrino) or [OPL](https://github.com/ps2homebrew/Open-PS2-Loader). PS1 VCD and BIN/CUE images launch through [PSXCore](https://github.com/dnunezx/PSXCore).

## Library views

| View | Experience |
| --- | --- |
| List | A title list with a cover and spinning disc label. Choose Separate or Overlap artwork. |
| Collections | A PSBBN-inspired cover flow using square artwork. |
| Orbit | A rotating ring of covers with perspective, depth, and Random Scan. |
| 3D | A 6 × 4 display of game cases with a selected-cover preview and PS1 jewel-case styling. |
| Scroll | A horizontal logo strip above a cover carousel. Missing logos fall back to title text. |

## Requirements

- PlayStation 2: hardware testing has been performed on a fat PS2.
- Free McBoot memory card: enough space for the complete `APP_LUNA` folder.
- Internal ATA/exFAT HDD: the intended setup for library and artwork performance, with an MBR or GPT partition table and an exFAT partition.
- Compatible network adapter or HDD bridge: hardware testing used a GameStar PS2 SATA HDD Adapter.
- Optional artwork: games can launch without it. Use [OrbitPS2 Manager — LUNA Edition](https://github.com/dnunezx/OrbitPS2-Manager-LUNA-edition) to prepare the library and artwork.

Choose other storage sources under **Start → System Configuration → Storage**. Artwork performance on slower devices can affect navigation.

## Installation

These steps use a memory card in slot 1 (`mc0:`), a working FMCB setup, and a USB drive your PS2 can read.

1. Download the package ending in `-FMCB-mc0.zip` from [LUNA Releases](https://github.com/dnunezx/LUNA/releases).
2. Extract it and copy the complete `APP_LUNA` folder to the USB drive's root.
3. On the PS2, open uLaunchELF or wLaunchELF from FMCB. Copy `APP_LUNA` from `mass:/` to `mc0:/`.
4. Open FMCB Configurator, add a menu item named LUNA, and set its path to `mc0:/APP_LUNA/luna.elf`. Save the FMCB configuration.
5. Connect the prepared game drive and start LUNA from FMCB.

Keep the application folder intact:

```text
mc0:/APP_LUNA/
  luna.elf
  luna.yaml
  neutrino.elf
  psxcore-runtime-bootstrap.elf
  ambient.adp
  config/
  modules/
  opl/
```

### Ambient music

The release includes `ambient.adp` inside `APP_LUNA`. Copy the complete folder to your memory card and background music will play by default on a fresh setup. The soundtrack uses about 0.52 MiB of memory-card space.

If you boot LUNA from another drive, keep `ambient.adp` next to the `luna.elf` you launch.

To turn music on or off, open **Start → Appearance → Ambient Sound**. LUNA keeps your saved setting when you upgrade.

## Preparing your library

```text
/CD/                         PS2 CD images
/DVD/                        PS2 DVD images
/VCD/                        Default folder for PS1 VCDs and BIN/CUE games
/EMBER/games/<Game Name>/    Existing Ember BIN/CUE library
/ART/                        Cover and disc artwork
/ART/PSBBN/                  Square artwork
/ART/SCROLL/                 Scroll logos
/CHT/                        Raw PS2RD cheat files
/VMC/                        PS2 virtual memory cards
/LUNA/                       Library state and settings
```

### PlayStation setup

The paired PSXCore build supports internal ATA and USB drives. It adds experimental PS1 support for MX4SIO, i.LINK, MMCE, APA/PFS and UDPFS. Enable the desired source in LUNA and rescan. Physical-device validation is pending for the new modes.

| Source | PS1 location and saves |
| --- | --- |
| MX4SIO or i.LINK | Use the mounted FAT volume for the game and virtual cards. |
| MMCE | Use one adapter slot for the game and default virtual cards. Back up the starting cards together with every .np0, .np1 and .ok file. |
| APA hard disk | Store PS1 files on the mounted OPL filesystem. On __common use /OPL/VCD for games. Keep /POPS at the partition root. Raw HDLoader partitions remain for PS2 games. |
| UDPFS | Enable USB too. The share holds game files, firmware and set metadata. Choose a USB drive for PS1 cards when more than one is attached. |

The first launch needs write access to create a volume marker. Disc grouping and changes to saved order can also write metadata. Keep all discs together. These modes use virtual cards. MX4SIO and MMCE use conflicting drivers, so enable one at a time.

Use `/VCD/` for `.VCD` files and new BIN/CUE games. LUNA also reads BIN/CUE games from Ember's existing layout, `/EMBER/games/<Game Name>/`. [Ember setup guide](https://gageformer.github.io/Ember/download.html#setup)

```text
/VCD/Ridge Racer/Ridge Racer.cue
/VCD/Ridge Racer/Ridge Racer.bin
```

Keep each BIN at the relative path named in the cue sheet. LUNA lists the cue sheet as the game entry. PSXCore supports a raw `MODE2/2352` data track and optional raw audio tracks across one or more BIN files. Both `FILE "Game (Track 1).bin" BINARY` and `FILE Game (Track 1).bin BINARY` work.

Place both supported POPS firmware files on the same drive as the game images, including games in the Ember folder.

```text
/POPS/POPS.ELF
/POPS/IOPRP252.IMG
```

Sony's POPS runtime is proprietary and is not included. LUNA checks the firmware's size and SHA-256 before launch and reports missing or mismatched files. Keep `psxcore-runtime-bootstrap.elf` beside `neutrino.elf` in `APP_LUNA`.

Press L3 to choose **Mix** or **PS1**, select a game, and press Cross. Missing default virtual cards are created automatically. Choose a named pair in the game's memory-card settings for separate saves. **Game Options** also offers per-game **Code Validation** and **HDTV Fix** settings.

### Multi-disc games

A disc set combines two to four CUE or VCD images on one supported game volume into one library entry with a shared virtual memory-card pair. You can mix formats. Select one CUE per disc and keep its BIN tracks in place. PSXCore reads them directly without conversion.

On a complete scan, LUNA groups matching names such as `Game (Disc 1).cue` and `Game (Disc 2).cue`. It also recognizes labels such as `Game-CD1`, `Game [Disk 02]` and `Game - Disc 1 of 3`. A game database is unnecessary. Each disc can have a different serial.

You can keep each disc in its own folder. For example, `Game (Disc 1)/Game (Disc 1).cue` and `Game (Disc 2)/Game (Disc 2).cue` belong to one set. When a folder and its image both give a disc number or total, those labels must agree.

Check the disc count before playing. Missing numbers, duplicate positions and conflicting editions can leave discs listed separately. Without a stated total, LUNA cannot tell whether the final disc is missing. Use **Manage discs** to save an order for any set. Saved playlists take priority over the labels.

#### Create a set in LUNA

1. Highlight one of the game's discs and open Triangle → Game → Discs.
2. Select **Manage discs**. You will see the detected or saved order, or just the selected image for a new set.
3. Use **Add disc** for missing CUE or VCD images. Select an entry to **Move earlier**, **Move later**, or **Remove disc**. The first entry is Disc 1.
4. Choose Save disc set, enter a name when creating a new set, and confirm. LUNA saves an `.m3u` playlist and refreshes the library. If prompted, rescan the drive through **Start → System Configuration → Storage**.
5. Highlight the grouped entry. Under Game → Discs → Start disc, choose the disc to boot and press Start to save. Return to the library and press Cross to launch.

LUNA validates the full contents of each disc before launch. This can take time over USB. If you intentionally replace a disc image and LUNA reports that its contents changed, open **Manage discs**, select that disc, and choose **Revalidate image**.

#### Swap discs during play

Launch the grouped entry. When the game asks for another disc, hold **L1 + L2 + R1 + R2 + Start + Select** on controller 1 to open the PS1 in-game menu. Choose **Change Disc** and select the disc by its number in the set.

You can also hold **L2 + R2 + Select** with a D-pad direction, then release all buttons to insert the disc. Follow the mapping shown before launch. Up selects the starting disc, followed by Right, Down, and Left in disc order, wrapping to Disc 1 as needed.

## Controls

| Button | Library action |
| --- | --- |
| Cross | Launch the selected game. |
| Circle | Switch to the next enabled view. |
| Triangle | Open Options. |
| Start | Open the main menu. |
| Select | Switch between All and Favorites. |
| L3 | Cycle Mix → PS2 → PS1 in PSXCore-enabled builds. |
| Hold R1 | Open the quick menu. |
| Square in List | Add or remove the selected Favorite. |
| Square in Orbit | Start Random Scan; navigation cancels it. |
| L2 / R2 in List or 3D | Move between pages. |
| Hold L2 / R2 in Collections | Fast scan through covers. |

While holding R1, use Cross to toggle the Favorites filter, Circle to toggle the selected Favorite, Triangle for Options, L3 for the platform filter, or R3 for Orbit Random Scan.

### In-game return

Hold **L1 + L2 + R1 + R2 + Start + Select** in a supported game.

- **PS1** opens the PSXCore menu. Choose **Return** to go back to LUNA or **Keep Playing** to resume.
- **PS2** uses the selected loader's in-game return support. To change the destination, go to **Start → System Configuration → PS2 IGR Return** and choose a LUNA ELF, or restore the configured path.

## Menus and homebrew

- **Start → Apps** lists homebrew shortcuts, discovers apps on supported devices, and imports OPL app shortcuts. In **File Explorer**, select an ELF and use **Add to Apps** to save a shortcut.
- **Start → File Explorer** lets you browse drives, queue files for copying, and manage files. Lists display up to seven rows and scroll to keep the selected item visible.
- **Start → Appearance** lets you customize backgrounds, Ambient Orbs, menu cube color, finish and glow, and animation presets.
- **Start → System Configuration → ROCKET Quick Play** controls whether LUNA remembers the last PS2 game for the ROCKET shortcut.

## Memory cards

Open **Start → System Configuration → Memory Cards** to manage PlayStation or PlayStation 2 cards. For a specific title, open **Game Options → Memory Cards** to choose its cards.

### PlayStation

Use the default shared virtual cards on the game drive, or create and assign a named pair through the game's memory-card settings. Press Start in game settings to save the assignment.

```text
/POPS/ps1emu/card0              Default shared slot 1
/POPS/ps1emu/card1              Default shared slot 2
/POPS/CARDS/<name>/card0.vmc     Named pair, slot 1
/POPS/CARDS/<name>/card1.vmc     Named pair, slot 2
```

Each card is 128 KB. **Back up both cards** requires two readable virtual cards and verifies both copies. If you have only one virtual card, open its slot and choose **Back Up**. Incomplete recovery copies stay separate from backups that can restore both cards.

The manager also supports import, export and recovery of interrupted card operations. Importing into a shared card affects every game using it. Real-game save and reload testing is ongoing.

For a single-disc ATA or USB game, **Slot 1 source** can use a writable physical PS1 card or compatible MMCE card in the console's second memory-card slot. The other in-game card stays virtual. MMCE Game ID requires sd2psXtd with PS1 Game ID enabled and an existing channel 1 card image for the game.

### PlayStation 2

Assign virtual memory cards per game from `/VMC/` on supported local storage. **Game Options → Memory Cards** also lets you disable virtual cards and use physical cards for that title.

## Storage

**MMCE Game ID switching:** enable the existing option in **Start → System Configuration → Storage**
to select per-game cards on compatible MMCE devices. It is off by default and does
not require MMCE to be enabled as a library source. MX4SIO must be inactive.

The card holding the launcher switches only after the launch files are loaded
and when in-game return is available. In-game return restores switched cards to
their boot cards before LUNA reloads. Physical reset and power-cycle behavior
follow the memory card's own startup configuration.

**Start → System Configuration → Storage** selects ATA/exFAT HDD, APA/HDLoader HDD, USB, MX4SIO, MMCE, iLink, or UDPFS. Toggle sources and choose **Apply changes & scan**, rescan one enabled source with Square, or rescan all enabled devices. MX4SIO and MMCE cannot be selected together. UDPFS needs Ethernet and a running server; its console-IP setting is the PS2's address.

## Artwork

Artwork is optional. LUNA uses title IDs and these PNG naming conventions:

```text
/ART/<TITLE_ID>_COV.png         Cover artwork
/ART/<TITLE_ID>_ICO.png         Optional disc label
/ART/PSBBN/<TITLE_ID>.png       Square artwork for Collections and Orbit
/ART/SCROLL/<TITLE_ID>_LGO.png  Optional logo for Scroll and Game Options
```

Game Options falls back to the game's title text when its logo is missing.

## Credits

LUNA builds on years of work by the PlayStation 2 homebrew community.

**LUNA and PSXCore:** Danny Nunez ([dnunezx](https://github.com/dnunezx)), 2026. Existing upstream authorship and license notices remain with their respective projects.

**NHDDL:** Ivan V ([pcm720](https://github.com/pcm720)), whose [NHDDL](https://github.com/pcm720/nhddl) provides the foundation for LUNA’s frontend.

**Neutrino:** Rick Gaiser (Maximus32 / [ps2max32](https://github.com/ps2max32)) and contributors, for the [Neutrino](https://github.com/ps2max32/neutrino) game runtime and associated driver work, including network transports and MX4SIO contributions.

### Open PS2 Loader

Special thanks to **[Ifcaro](https://github.com/ifcaro) and [jimmikaelkael](https://github.com/jimmikaelkael)**, OPL’s original developers, and **[Polo / polo35](https://github.com/ps2homebrew/Open-PS2-Loader/blob/master/CREDITS)**, whose HD Project formed its original code foundation.

We also acknowledge **[volca, izdubar, hominem.te.esse, BatRastard, crazyc, dlanor, doctorxyz, and reprep](https://github.com/ps2homebrew/Open-PS2-Loader/blob/master/CREDITS)**; **[belek666](https://github.com/belek666)**; the contributors credited elsewhere in this section; and the wider OPL development, testing, and maintenance community.

LUNA uses OPL game-core code and preserves its upstream attribution.

**Active upstream:** [Open PS2 Loader — ps2homebrew](https://github.com/ps2homebrew/Open-PS2-Loader)

**Full acknowledgements:** [Official OPL credits](https://github.com/ps2homebrew/Open-PS2-Loader/blob/master/CREDITS)

### Drivers, filesystems, and libraries

**[ps2dev / PS2SDK contributors:](https://github.com/ps2dev/ps2sdk)** The development foundation and drivers for storage, filesystems, controllers, memory cards, networking, and audio.

**[Marcus R. Brown:](https://github.com/ps2homebrew/Open-PS2-Loader/blob/master/CREDITS)** Original DEV9 and ATAD driver work and related code inherited through PS2SDK and OPL.

**[SP193:](https://github.com/sp193)** iLink driver work, alongside contributions to OPL and PS2SDK.

**[MMCE authors and contributors:](https://github.com/ps2-mmce/mmceman)** MMCEMAN and the MMCE driver family used for compatible memory-card devices.

**[Warksmith:](https://github.com/Warksmith)** MMCE Game ID integration, timer-independent polling, and launcher boot-card protection.

**[Wisi:](https://github.com/wisi-w)** SIO2 research and documentation, and original MX4SIO work.

**[ChaN — FatFs:](https://elm-chan.org/fsw/ff/)** The FAT/exFAT filesystem library used through PS2SDK.

**[Mathias Lafeldt (misfire):](https://github.com/mlafeldt)** Cheat-engine code inherited through Neutrino and OPL, and OPL contributions.

**[gsKit / dmaKit contributors:](https://github.com/ps2dev/gsKit)** Graphics and DMA libraries.

**[libpng](https://www.libpng.org/pub/png/libpng.html), [zlib](https://zlib.net/), and [libtiff](https://libtiff.gitlab.io/libtiff/) contributors:** Image and compression libraries used by LUNA’s graphics dependencies.

### Design, assets, and community

**[CosmicScale](https://github.com/CosmicScale) and the [PSBBN Definitive Project:](https://github.com/CosmicScale/PSBBN-Definitive-Project)** Design inspiration and assets.

**[NathanNeurotic (Ripto):](https://github.com/NathanNeurotic)** Help with ambient orbs.

**[aap:](https://github.com/aap/osdbits)** OSDSYS reverse engineering.

**[Kenney:](https://www.kenney.nl/)** CC0 input-prompt assets.

Thank you to all LUNA beta testers and the wider PS2 homebrew community.

See [AUTHORS.md](https://github.com/dnunezx/LUNA/blob/main/AUTHORS.md), [UPSTREAM.md](https://github.com/dnunezx/LUNA/blob/main/UPSTREAM.md), the preserved licenses in [LICENSES](https://github.com/dnunezx/LUNA/tree/main/LICENSES), and individual dependency notices for further attribution and source lineage.

Games, Sony firmware, and proprietary POPS runtime files are not distributed in this source repository.

### PSBBN-Nexus wallpaper

Sony Interactive Entertainment has no affiliation with or endorsement of LUNA. PlayStation, PlayStation 2, and PlayStation Broadband Navigator are trademarks of their respective owners.
