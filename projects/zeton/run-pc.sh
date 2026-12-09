#!/usr/bin/env bash
# fake SD card in pc/sdcard/sdmc:/
# arrows, Enter=A, Backspace=B, C=X, Q/E=L/R, 1/3=ZL/ZR, Tab=-, P=+, V=Y, F11=fullscreen
set -e
cd "$(dirname "$0")"
SD="$PWD/pc/sdcard"
if [[ ! -d "$SD/sdmc:" ]]; then
  echo "Creating demo SD card in $SD"
  R="$SD/sdmc:/roms"
  mkdir -p "$R"/{nes,snes,gba,gb,md} "$SD/sdmc:/retroarch/cores"
  for g in "Mega Quest (USA)" "Pixel Racer (Europe)" "Star Pilot (Japan) [T-En]" "Tiny Knight (USA) (Rev 1)" \
           "Cave Runner" "Dragon Valley (USA)" "Moon Base (World)" "Neon City (USA)" "Ocean Drift (Europe)" \
           "Rocket Pals (USA)" "Sky Fortress (Japan)" "Turbo Ghosts (USA)"; do touch "$R/nes/$g.nes"; done
  for g in "Crystal Saga (USA)" "Hyper Kart (Europe)" "Iron Fist Arena (USA)" "Forest Spirit (Japan)"; do touch "$R/snes/$g.sfc"; done
  for g in "Pocket Critters (USA)" "Shadow Ninja Advance (Europe)" "Tactics Tales (USA)"; do touch "$R/gba/$g.gba"; done
  touch "$R/gb/Brick Drop (World).gb" "$R/md/Comet Dash.md"
  for c in fceumm snes9x mgba gambatte; do touch "$SD/sdmc:/retroarch/cores/${c}_libretro_libnx.nro"; done
fi
ZETON_ROMFS="$PWD/romfs" ZETON_SDCARD="$SD" exec ./pc/zeton-pc
