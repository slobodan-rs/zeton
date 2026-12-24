<picture>
  <source media="(prefers-color-scheme: dark)" srcset="projects/zeton/assets/logo-dark.png">
  <img alt="Жeton" src="projects/zeton/assets/logo-light.png" width="260">
</picture>

> **Žeton** (ZHEH-ton, "zh" as in "vision"): Serbian for "arcade token".
> A game launcher for Switch and Switch 2 (kaiHEN), running its own builds of RetroArch's cores.

Zeton lists your games by system, with box art, and starts them with one press. Games run on
Zeton's own builds of the RetroArch cores, so there is no RetroArch menu in the way: + and −
together open a small pause menu, and Exit Game brings you back to Zeton.

## Features

- one list per system, plus Recent and Favorites
- box art downloaded automatically (libretro-thumbnails)
- in-game menu: Resume, Save Game, Load Game (10 slots), Restart, Exit Game
- "Continue where you left off": the game is saved when you quit and picks up there next time
- hotkeys for save, load and 2x speed
- even, sharp pixels for 2D systems, higher resolution for N64, PlayStation and Dreamcast
- DS with three screen layouts, switched with one button
- N64 and Dreamcast on Switch 2 drawn with Vulkan
- detached Joy-Con for two players
- save sync between two consoles, over Wi-Fi or directly
- light and dark theme, following the console by default
- English, Српски, Русский, Italiano, Français, Español

## Installing

You need a Switch running homebrew (Atmosphère), or a Switch 2 with kaiHEN.

1. Download `zeton-<version>-switch1.zip` or `zeton-<version>-switch2.zip` from Releases.
2. Extract it to the root of your SD card. It holds the app (`switch/zeton.nro`) and the cores.
3. Put your games in `sdmc:/roms/<system>/`, for example `sdmc:/roms/snes/`.
4. Start Zeton from hbmenu.

| System                               | Folder            | Core                                                 |
| ------------------------------------ | ----------------- | ---------------------------------------------------- |
| NES                                  | `nes`             | fceumm                                               |
| SNES                                 | `snes`            | snes9x                                               |
| Game Boy / Color                     | `gb`, `gbc`       | gambatte                                             |
| Game Boy Advance                     | `gba`             | mgba                                                 |
| Mega Drive, Master System, Game Gear | `md`, `sms`, `gg` | genesis_plus_gx                                      |
| PC Engine                            | `pce`             | mednafen_pce_fast                                    |
| PlayStation                          | `psx`             | pcsx_rearmed                                         |
| Nintendo 64                          | `n64`             | mupen64plus_next                                     |
| Arcade                               | `arcade`          | fbneo                                                |
| DS                                   | `nds`             | melonds (melonDS DS)                                 |
| Dreamcast                            | `dc`              | flycast                                              |

Common other folder names work too, like `genesis`, `megadrive`, `famicom` or `sfc`.
The ROMs folder and each system's folder can be changed in settings. Systems without a Zeton core
use RetroArch's cores if you have them; those show RetroArch's own menu in game.

### BIOS files

Some systems need the console's own BIOS, which Zeton can't include. They go in the same folder
RetroArch uses, `sdmc:/retroarch/cores/system/` on Switch 1 and `sdmc:/retroarch/system/` on
Switch 2. File names have to match exactly, in lower case.

| System              | File                                                                  | Needed                                             |
| ------------------- | --------------------------------------------------------------------- | -------------------------------------------------- |
| PlayStation         | `scph5501.bin` (USA), `scph5500.bin` (Japan), `scph5502.bin` (Europe) | recommended: most games run without it, some don't |
| PC Engine CD        | `syscard3.pce`                                                        | for CD games                                       |
| Famicom Disk System | `disksys.rom`                                                         | for `.fds` games                                   |
| Game Boy Advance    | `gba_bios.bin`                                                        | no, optional                                       |
| DS                  | none, the core has its own                                            | no                                                 |
| Dreamcast           | `dc/dc_boot.bin`, `dc/dc_flash.bin` (in a `dc` folder)                | no, the core has its own; a few games want the real one |
| Neo Geo (arcade)    | `neogeo.zip`, next to the games in `roms/arcade/`                     | for Neo Geo games                                  |

Arcade games have to be FBNeo sets, zipped and named the FBNeo way (`sf2.zip`, `mslug.zip`).
Sets made for another emulator or another FBNeo version often don't start. Zeton shows the full
game names and leaves BIOS sets such as `neogeo.zip` out of the list.

Pictures are found even when file names are a little off, but No-Intro names like
`Some Game (USA).sfc` match best. Settings → Library picks box art, title screens or screenshots.

### Pictures without internet on the console

`projects/zeton/tools/zeton-art.py` does the download from a computer. It reads the ROM folders
on the SD card, over FTP (ftpd, sys-ftpd) or with the card in the computer, and saves the
pictures where Zeton looks for them. It needs only Python 3.

```
python3 zeton-art.py ftp://192.168.1.20:5000
python3 zeton-art.py /run/media/you/SWITCH
```

## Using it

| In Zeton            |                                                                      |
| ------------------- | -------------------------------------------------------------------- |
| A                   | play                                                                 |
| X                   | add to favorites                                                     |
| L / R, ZL / ZR      | previous / next system                                               |
| left / right        | jump 5 games (on Favorites: move around the board)                   |
| + or Y on Favorites | arrange: size, move (or hold a game on the touch screen and drag it) |
| −                   | settings                                                             |
| hold B              | quit                                                                 |

| In a game        |                            |
| ---------------- | -------------------------- |
| + and − together | pause menu                 |
| − and R          | save to the current slot   |
| hold − and L     | load from the current slot |
| − and ZL or ZR   | 2x speed on / off          |

"Continue where you left off" is in Settings → Gameplay. It only saves when you leave with Exit
Game; closing the software from the HOME menu skips it.

### Two players on detached Joy-Con

Settings → Gameplay → Detached Joy-Con. On Automatic, a game starts with both Joy-Con as one
controller. Hold one sideways and press SL + SR to split them into two players; press L on the
left one and R on the right one together to join them again. A lone Joy-Con has only + or −, so
hold it for a second to open the pause menu.

Held sideways with SL and SR on top, a lone Joy-Con plays like this:

| Joy-Con | In the game |
|---|---|
| Stick | D-pad (N64: the stick) |
| Bottom, right, top, left button | B, A, X, Y |
| SL / SR | L / R |
| + or − | Start, for that player |
| Stick click | Select; Coin in arcade games |

- **NES, Game Boy:** SL is Select too.
- **N64:** SL is Z and SR is R. The top button is C-up and the left one C-left; hold the stick
  in and the four buttons are the four C buttons. There is no L and no D-pad.
- **PlayStation:** there is no L2 or R2.
- **Dreamcast:** there are no triggers.

Many NES games read Start and Select from player 1 only, as on the real console.

### DS

| On the DS           |                                                              |
| ------------------- | ------------------------------------------------------------ |
| D-pad or left stick | D-pad                                                        |
| touch screen        | the DS touch screen                                          |
| right stick, ZR     | move a pointer on the touch screen, ZR touches               |
| R3 (right stick in) | next screen layout                                           |
| ZL and Y            | close / open the lid                                         |

R3 goes through three layouts: the screens side by side, then turned for holding the console
upright with its left side up, like a book, then one above the other. Side by side is the first
one; the layout you chose last is kept for every game. The pause menu stays the normal way round.

### Dreamcast

Games go in `roms/dc/` as `.chd`, `.cdi` or `.gdi` (a `.gdi` with its track files next to it).
The buttons are where they are on the Dreamcast pad, ZL and ZR are the triggers and + is Start.
The memory card (VMU) is shared by all games, as on the console, and is synced with the saves.

### Save sync

Settings → Gameplay → Sync saves with another Switch copies saves (and optionally save states)
between two consoles, whichever is newer. Same Wi-Fi: one console waits, the other finds it.
Direct, without a router: Switch 2 waits and Switch 1 finds; on Switch 1 start Zeton from the
album, not through a game, or it can't connect. Saves are shared with RetroArch, and every file
that gets replaced is kept in `sdmc:/config/zeton/sync-backup/`.

Settings are kept in `sdmc:/config/zeton/` and box art in `sdmc:/config/zeton/boxart/`.

## Building

Everything builds in podman containers, nothing is installed on the host.

```
./build.sh projects/zeton switch1   # projects/zeton/out/zeton-switch1.nro
./build.sh projects/zeton switch2   # projects/zeton/out/zeton-switch2.nro (kaiHEN)
./build.sh projects/zeton both
./build.sh projects/zeton pc        # PC preview
./build.sh image                    # rebuild the toolchain image
```

- `Containerfile`: devkitA64, SDL2/curl portlibs, ounce-devkit (libounce, ouncevk, libkaihen)
- `Containerfile.pc`: Fedora + SDL2 for the PC preview

`./release.sh` zips the built app and cores into `release/`, one SD card layout per console,
with the licenses and a list of the exact source commits.

### Cores

```
cores/build-cores.sh switch1 [core...]   # cores/out/switch1/
cores/build-cores.sh switch2 [core...]   # cores/out/switch2/
```

How the cores are built and what the patch changes: [cores/README.md](cores/README.md).

### PC preview

`./run-pc.sh` in `projects/zeton`. Keys: arrows, Enter/Z = A, Backspace/X = B, C = X, Q/E = L/R,
1/3 = ZL/ZR, Tab = −, P = +, V = Y, F11 fullscreen.

Env vars: `ZETON_WINDOW=1920x1080`, `ZETON_SYSTEM_THEME=dark`, `ZETON_SETTINGS=1` (open settings),
`ZETON_EXIT_HOLD=0.6` (show the quit ring), `ZETON_AIRPLANE=1`, `ZETON_SCREENSHOT=out.bmp`.

## Legal

Zeton is an independent homebrew project. It is not affiliated with, endorsed by or sponsored by
Nintendo or any other console maker. Nintendo Switch is a trademark of Nintendo Co., Ltd. Other
system and game names are trademarks of their owners and are only used to describe compatibility.

Zeton does not include or link to games, ROMs, BIOS files, firmware, keys or any tool to get around
copy protection. Use only games you own and dumped yourself, and follow the laws where you live.
Box art is downloaded by your own console or computer from the public libretro-thumbnails collection.

Running homebrew needs a modified console. That is your choice and your risk: it can void your
warranty and can get the console banned from online services. The software is provided "as is",
without warranty of any kind (see sections 15 and 16 of the GPL).

## License

Copyright (C) 2026 the Zeton authors

This project is free software under the GNU General Public License v3.0, see [LICENSE](LICENSE).
You can use, change and share it, as long as your version stays under the GPL with its source.

### Name and logo

The name Žeton (Жeton) and its logo are not covered by the GPL. If you share a modified version,
give it a different name and logo, and don't present it as Žeton.

### Third party

RetroArch is GPLv3 (our changes are in `cores/patches/`), the cores are GPLv2/MPL, snes9x,
genesis_plus_gx and fbneo are non-commercial only. Montserrat (`romfs/fonts/`: the logo
and letters the system font lacks) is SIL OFL 1.1. Everything else uses the console's system font.
