# DS: melonDS DS goes through CMake, so it gets a script of its own. The result is one object with
# only the retro_* entry points visible; RetroArch has its own copies of everything else.
# Runs in the container from src/cores/melondsds: bash /work/melonds/build.sh switch1|switch2
set -e
T=$1; J=${J:-$(nproc)}
P=$DEVKITPRO/devkitA64/bin/aarch64-none-elf-

configure() { # $1 = target; switch2 reuses the sources switch1 fetched
  local t=$1 b=build-$1 tc=$DEVKITPRO/cmake/Switch.cmake x=""
  if [ $t = switch2 ]; then
    tc=$DEVKITPRO/libounce/cmake/Switch2.cmake
    mkdir -p $b/_deps
    for d in melonDS libretro-common embed-binaries glm zlib libslirp pntr fmt yamc span-lite date; do
      l=$(echo $d | tr A-Z a-z); u=$(echo $d | tr a-z- A-Z-)
      x="$x -DFETCHCONTENT_SOURCE_DIR_$u=$PWD/build-switch1/_deps/$l-src"
      # cmake modules are looked up under this build's own _deps
      [ -e $b/_deps/$l-src ] || ln -s ../../build-switch1/_deps/$l-src $b/_deps/$l-src
    done
  fi
  mkdir -p $b
  cmake -S . -B $b -DCMAKE_TOOLCHAIN_FILE=$tc -DCMAKE_BUILD_TYPE=Release -DENABLE_OPENGL=OFF -DENABLE_JIT=ON \
    -DENABLE_DYNAMIC=OFF -DENABLE_LTO_RELEASE=OFF -DFETCHCONTENT_UPDATES_DISCONNECTED=ON "-DCMAKE_C_FLAGS=-Dif_nametoindex\(x\)=0" $x > $b/conf.txt 2>&1 \
    || { tail -30 $b/conf.txt; exit 1; }
}

[ $T = switch1 ] || [ -d build-switch1/_deps/melonds-src ] || configure switch1
configure $T
# melonDS itself: the JIT on the Switch's own code memory, threads on cores 1 and 2
D=build-switch1/_deps/melonds-src
MELONDS=16f127dbb587a73371827ce79689c5d237c4b59b # melonDS DS fetches a branch; the patch is for this commit
if [ "$(git -C $D rev-parse HEAD)" != $MELONDS ]; then git -C $D fetch -q origin $MELONDS && git -C $D checkout -q -f $MELONDS; fi
git -C $D apply --reverse --check /work/melonds/melonDS.patch 2>/dev/null || git -C $D apply /work/melonds/melonDS.patch

B=build-$T
cmake --build $B --target melondsds_libretro -j$J > $B/log.txt 2>&1 || { grep -E "error|undefined" $B/log.txt | head -20; exit 1; }
cd $B
LIBS=$(find . -name '*.a' -not -path '*LTOTest*' -not -name 'melondsds*' -not -name melonds.a)
${P}ld -r --force-group-allocation -o core.o --whole-archive src/libretro/melondsds_libretro.a --no-whole-archive --start-group $LIBS --end-group
${P}nm -g --defined-only core.o | awk '{print $3}' | grep -xE 'retro_(set_(environment|video_refresh|audio_sample|audio_sample_batch|input_poll|input_state|controller_port_device)|init|deinit|api_version|get_(system_info|system_av_info|region|memory_data|memory_size)|reset|run|serialize_size|serialize|unserialize|cheat_reset|cheat_set|load_game|load_game_special|unload_game)' | sort -u > keep.txt
[ $(wc -l < keep.txt) = 25 ] || { echo "expected 25 entry points, got $(wc -l < keep.txt)"; exit 1; }
${P}objcopy --strip-debug --keep-global-symbols=keep.txt core.o
rm -f melonds.a; ${P}gcc-ar rcs melonds.a core.o
