#!/usr/bin/env bash
# ./release.sh [switch1] [switch2]: zips the built app and cores, release/zeton-<version>-<target>.zip
# Build first: ./build.sh projects/zeton both, cores/build-cores.sh switch1, cores/build-cores.sh switch2
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
APP="$HERE/projects/zeton"
CORES="$HERE/cores"
VER="$(sed -n 's/.*ZETON_VERSION "\(.*\)"/\1/p' "$APP/source/version.hpp")"
OUT="$HERE/release"
rm -rf "$OUT/tmp"
mkdir -p "$OUT/tmp"

licenses() { # $1 = dir
  mkdir -p "$1"
  cp "$HERE/LICENSE" "$1/Zeton-GPL-3.0.txt"
  cp "$CORES/src/RetroArch/COPYING" "$1/RetroArch-GPL-3.0.txt"
  cp "$APP/romfs/fonts/Montserrat-OFL.txt" "$1/Montserrat-OFL.txt"
  for d in "$CORES"/src/cores/*/; do
    n="$(basename "$d")"
    f="$(ls "$d" | grep -iE '^(license|copying)' | head -1)"
    [[ -n "$f" ]] && cp "$d/$f" "$1/$n-$f"
  done
}

sources() { # $1 = file
  {
    echo "Zeton $VER"
    echo "source: https://github.com/slobodan-rs/zeton at $(git -C "$HERE" rev-parse HEAD)"
    echo
    echo "RetroArch https://github.com/libretro/RetroArch $(sed -n 's/^RA_COMMIT=//p' "$CORES/build-cores.sh")"
    echo "with cores/patches/ from the Zeton source"
    for d in "$CORES"/src/cores/*/; do
      echo "$(basename "$d") $(git -C "$d" remote get-url origin) $(git -C "$d" rev-parse HEAD)"
    done
    m="$CORES/src/cores/melondsds/build-switch1/_deps/melonds-src"
    [[ -d "$m" ]] && echo "melonDS (inside melondsds) $(git -C "$m" remote get-url origin) $(git -C "$m" rev-parse HEAD), with cores/melonds/melonDS.patch"
  } > "$1"
}

pack() { # $1 = switch1|switch2, $2 = cores folder on the SD card
  local t="$1" root="$OUT/tmp/$1"
  [[ -f "$APP/out/zeton-$t.nro" ]] || { echo "missing $APP/out/zeton-$t.nro"; exit 1; }
  ls "$CORES/out/$t/"*.nro >/dev/null 2>&1 || { echo "missing cores in $CORES/out/$t"; exit 1; }
  mkdir -p "$root/switch" "$root/$2"
  cp "$APP/out/zeton-$t.nro" "$root/switch/zeton.nro"
  cp "$CORES/out/$t/"*.nro "$root/$2/"
  licenses "$root/zeton/licenses"
  mkdir -p "$root/zeton/tools" && cp "$APP/tools/zeton-art.py" "$root/zeton/tools/"
  sources "$root/zeton/SOURCES.txt"
  rm -f "$OUT/zeton-$VER-$t.zip"
  (cd "$root" && python3 -c 'import sys, os, zipfile
with zipfile.ZipFile(sys.argv[1], "w", zipfile.ZIP_DEFLATED) as z:
    for d, _, fs in sorted(os.walk(".")):
        for f in sorted(fs): z.write(os.path.join(d, f), os.path.relpath(os.path.join(d, f)))' "$OUT/zeton-$VER-$t.zip")
  echo ">> release/zeton-$VER-$t.zip"
}

for t in ${@:-switch1 switch2}; do
  case "$t" in
    switch1) pack switch1 zeton/cores ;;
    switch2) pack switch2 zeton/switch2/cores ;;
    *) echo "unknown target $t"; exit 1 ;;
  esac
done
rm -rf "$OUT/tmp"
