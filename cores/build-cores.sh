#!/usr/bin/env bash
# Patched RetroArch + one core per .nro.
# cores/build-cores.sh [switch1|switch2] [core...]  ->  cores/out/<target>/
# Both makefiles build in-tree, so switch2 gets its own worktree.
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(dirname "$HERE")"
TARGET="${1:-switch1}"; shift || true
RA_COMMIT=282f3f097aebc33cdef793d6116f06c329b73c20

# name | repo | subdir | build command | lib | commit (update-cores.sh moves it)
MK="platform=libnx -j\$(nproc)"
MGBA_CMAKE="cmake -S . -B build-libnx -DCMAKE_TOOLCHAIN_FILE=\$DEVKITPRO/cmake/Switch.cmake -DBUILD_LIBRETRO=ON \
  -DLIBRETRO_STATIC=ON -DSKIP_LIBRARY=ON -DBUILD_QT=OFF -DBUILD_SDL=OFF -DBUILD_GL=OFF -DBUILD_GLES2=OFF \
  -DBUILD_GLES3=OFF -DUSE_EPOXY=OFF -DUSE_SQLITE3=OFF -DUSE_LIBZIP=OFF -DUSE_ELF=OFF -DUSE_FFMPEG=OFF \
  -DUSE_DISCORD_RPC=OFF -DUSE_LUA=OFF -DUSE_JSON_C=OFF -DENABLE_SCRIPTING=OFF -DCMAKE_BUILD_TYPE=Release \
  && cmake --build build-libnx --target mgba_libretro -j\$(nproc)"
CORES=(
  "fceumm|https://github.com/libretro/libretro-fceumm|.|make -f Makefile.libretro $MK|fceumm_libretro_libnx.a|fb919fb6fa881aaa6279b765d480220579e5c606"
  "snes9x|https://github.com/libretro/snes9x|libretro|make $MK|snes9x_libretro_libnx.a|f79edacc82d318420d463403b02bd7f4c2582566"
  "gambatte|https://github.com/libretro/gambatte-libretro|.|make $MK|gambatte_libretro_libnx.a|b14881d382d251c75dcf465ccc9e0f1e1bb39ca9"
  "mgba|https://github.com/libretro/mgba|.|$MGBA_CMAKE|build-libnx/mgba_libretro.a|0756cfb071bf1031b60777cfa02efa360a015c32"
  "genesis_plus_gx|https://github.com/libretro/Genesis-Plus-GX|.|make -f Makefile.libretro $MK|genesis_plus_gx_libretro_libnx.a|51348f65738b0c75f4b8b4488fbc67645e3769af"
  "mednafen_pce_fast|https://github.com/libretro/beetle-pce-fast-libretro|.|make $MK|mednafen_pce_fast_libretro_libnx.a|2e08e70fdb558ad865b738d48ffab5b03c4716e7"
  "pcsx_rearmed|https://github.com/libretro/pcsx_rearmed|.|make -f Makefile.libretro $MK|pcsx_rearmed_libretro_libnx.a|739260736b4d6ab22921ffd2391762476199c434"
  "mupen64plus_next|https://github.com/libretro/mupen64plus-libretro-nx|.|make $MK|mupen64plus_next_libretro_libnx.a|8623e490a8773fcb6c10f424cebbdb0ac44e88ea"
  "fbneo|https://github.com/libretro/FBNeo|src/burner/libretro|make $MK ENABLE_RECOMPILER_FRAMEWORK=0|fbneo_libretro_libnx.a|4985829256c84f298c481139585bbe1800470990"
)

case "$TARGET" in
  switch1) RA_NAME=RetroArch;         RA_MK="-f Makefile.libnx";                     RA_LIB=libretro_libnx.a;    RA_BIN=retroarch_switch ;;
  switch2) RA_NAME=RetroArch-switch2; RA_MK="-f Makefile.libounce HAVE_DYNAMIC=0";   RA_LIB=libretro_libounce.a; RA_BIN=retroarch ;;
  *) echo "usage: $0 [switch1|switch2] [core...]"; exit 1 ;;
esac
WANT=("$@")
# DS: CMake, pinned to melonDS DS 1.4.0; see melonds/build.sh
CORES+=("melonds|https://github.com/JesseTG/melonds-ds|.|bash /work/melonds/build.sh $TARGET|build-$TARGET/melonds.a|f394adbacb5722ee97c1b37c8064da9a25818310")
# Dreamcast: CMake, OpenGL on Switch 1, Vulkan on Switch 2; see flycast/build.sh
CORES+=("flycast|https://github.com/flyinghead/flycast|.|bash /work/flycast/build.sh $TARGET|build-$TARGET/flycast.a|6c97987589022eb883dcdc02c02ed69f1c44d247")

# extra make flags per target; a core that gets them builds in a tree of its own
declare -A TARGET_FLAGS=()
if [[ "$TARGET" == switch2 ]]; then
  # GLideN64 on GLES 3, parallel-RDP on Vulkan with the cxd4 RSP
  TARGET_FLAGS[mupen64plus_next]="GLES=1 GLES3=1 HAVE_PARALLEL_RDP=1 LLE=1 LIBNX=/opt/devkitpro/libounce"
fi

S="$ROOT/.podman"
P=(podman --root "$S/root" --runroot "$S/run" --tmpdir "$S/tmp")
IMAGE=switch-dev:latest
"${P[@]}" image exists "$IMAGE" || "$ROOT/build.sh" image
run() { "${P[@]}" run --rm -v "$HERE":/work:Z -w /work "$IMAGE" bash -lc "$*"; }

mkdir -p "$HERE/src" "$HERE/out/$TARGET" "$HERE/logs"

MAIN="$HERE/src/RetroArch"
if [[ ! -d "$MAIN/.git" ]]; then
  git clone --filter=blob:none https://github.com/libretro/RetroArch.git "$MAIN"
fi
RA="$HERE/src/$RA_NAME"
if [[ ! -e "$RA/.git" ]]; then
  git -C "$MAIN" fetch --depth 1 origin "$RA_COMMIT" 2>/dev/null || true
  git -C "$MAIN" worktree add --detach "$RA" "$RA_COMMIT"
fi
# clean tree every time, keep objects
if [[ "$(git -C "$RA" rev-parse HEAD)" != "$RA_COMMIT" ]]; then
  git -C "$RA" fetch --depth 1 origin "$RA_COMMIT" 2>/dev/null || true
fi
git -C "$RA" checkout -q -f "$RA_COMMIT"
git -C "$RA" reset -q
git -C "$RA" clean -fdq -e "*.o" -e "*.d" -e "*.a"
for p in "$HERE"/patches/*.patch; do git -C "$RA" apply "$p"; done

for entry in "${CORES[@]}"; do
  IFS='|' read -r name repo sub cmd lib pin <<<"$entry"
  if ((${#WANT[@]})) && [[ ! " ${WANT[*]} " == *" $name "* ]]; then continue; fi
  echo ">> $name"
  tree="$name"
  flags="${TARGET_FLAGS[$name]:-}"
  [[ -n "$flags" ]] && tree="$name-$TARGET"
  dir="$HERE/src/cores/$tree"
  [[ "$name" == melonds ]] && dir="$HERE/src/cores/melondsds"
  [[ -d "$dir/.git" ]] || git clone --depth 1 --recurse-submodules --shallow-submodules "$repo" "$dir"
  if [[ -n "${pin:-}" && "$(git -C "$dir" rev-parse HEAD)" != "$pin" ]]; then
    git -C "$dir" fetch -q --depth 1 origin "$pin" && git -C "$dir" checkout -q -f "$pin"
    git -C "$dir" submodule -q update --init --recursive --depth 1
  fi
  for p in "$HERE/patches/cores/$name"/*.patch; do
    [[ -e "$p" ]] || continue
    git -C "$dir" apply --reverse --check "$p" 2>/dev/null || git -C "$dir" apply "$p"
  done
  log="$HERE/logs/$TARGET-$name.log"
  # make doesn't notice a new libretro_libnx.a, so drop the old binary
  if ! run "set -e
      cd ${dir#$HERE/}/$sub && $cmd $flags && cd /work
      cp ${dir#$HERE/}/$sub/$lib src/$RA_NAME/$RA_LIB
      rm -f src/$RA_NAME/$RA_BIN.elf src/$RA_NAME/$RA_BIN.nro src/$RA_NAME/$RA_BIN.nacp
      make -C src/$RA_NAME $RA_MK -j\$(nproc)
      cp src/$RA_NAME/$RA_BIN.nro out/$TARGET/${name}_libretro_libnx.nro" >"$log" 2>&1; then
    echo "   FAILED, see $log"; tail -5 "$log"; continue
  fi
  echo "   out/$TARGET/${name}_libretro_libnx.nro"
done
