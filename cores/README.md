# Zeton cores

RetroArch 1.22.2 (pinned in `build-cores.sh`), patched and linked with one libretro core per .nro:
fceumm, snes9x, gambatte, mgba, genesis_plus_gx, mednafen_pce_fast, pcsx_rearmed,
mupen64plus_next, fbneo, melonds, flycast. Fixes a core needs go in `patches/cores/<core>/`.

```
./build-cores.sh switch1                # all cores, cores/out/switch1/
./build-cores.sh switch2 snes9x mgba    # only these, cores/out/switch2/
```

Every core is pinned to a commit in `build-cores.sh`, so a build gives the same cores on any
machine. Before a release, `update-cores.sh` moves each pin to the newest upstream commit, but only
where the new code leaves the files our patches change alone and the patches still apply; the
rest it only reports. RetroArch and melonDS DS are moved by hand. Build and test after it.

```
./update-cores.sh -n                    # only report what is new
./update-cores.sh                       # move the pins that are safe to move
```

Sources are cloned into `src/` and build logs go to `logs/<target>-<core>.log`. The core libraries
are built with `platform=libnx` for both consoles. RetroArch itself is built per console:
`Makefile.libnx` for Switch 1 and `Makefile.libounce HAVE_DYNAMIC=0` (OunceVK) for Switch 2, in a
separate worktree (`src/RetroArch-switch2`) because both build in-tree.

## DS (melonds)

melonDS DS 1.4.0 builds with CMake, so `melonds/build.sh` does it: it fetches melonDS DS's own
dependencies, applies `melonds/melonDS.patch` to melonDS itself and makes one object with only
the `retro_*` functions visible, which is linked into RetroArch like the other cores. The changes
to melonDS DS are in `patches/cores/melonds/`. Together they give:

- the JIT, on the Switch's code memory (Switch 1) or through kaiHEN (Switch 2)
- emulation threads on CPU cores 1 and 2
- three layouts on R3 (top-bottom, left-right, turned), the last one kept in
  `system/melonDS DS/screen_layout.txt`, and no on-screen layout text
- the left stick as a second d-pad
- no pcap, which the Switch doesn't have

## The patch

`patches/0001-zeton-runtime.patch` adds `zeton/zeton.c` and a few hooks. It only does anything
when Zeton started the core, which Zeton signals by writing `sdmc:/config/zeton/return`
(line 1: Zeton's own path, then `resume=0|1` and `lang=<code>`). Then the core:

- loads `sdmc:/config/zeton/retroarch.cfg` instead of the normal RetroArch config
- turns off RetroArch's menu and quit combos
- opens Zeton's pause menu on + and −, drawn as a RetroArch widget
- handles the hotkeys: − + R save, hold − + L load, − + ZL/ZR 2x speed
- with `resume=1`, saves an automatic state on exit and loads it on start
- returns to Zeton on exit instead of hbmenu

Without that file the core behaves exactly like stock RetroArch.

To change the patch, edit `src/RetroArch`, then:

```
cd src/RetroArch && git add -N zeton && git diff > ../../patches/0001-zeton-runtime.patch
```

The next `build-cores.sh` run resets both trees and applies it again.

## Dreamcast (flycast)

Flycast builds with CMake, so `flycast/build.sh` does it, pinned to one commit. Switch 1 draws
with OpenGL, Switch 2 with Vulkan on RetroArch's device. Like the DS core it becomes one object
with only the `retro_*` functions visible; on Switch 1 libretro-common's GL pointers are built
with `-fcommon` for that. `patches/cores/flycast/` makes the Switch 2 build a static library
instead of a loadable one. Upscaling sets `reicast_internal_resolution` from `zeton.c`.
