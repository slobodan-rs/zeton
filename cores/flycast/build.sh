# Dreamcast: Flycast goes through CMake. Switch 1 draws with OpenGL, Switch 2 with Vulkan.
# The result is one object with only the retro_* entry points visible; RetroArch has its own
# copies of zlib, libretro-common and the rest.
# Runs in the container from src/cores/flycast: bash /work/flycast/build.sh switch1|switch2
set -e
T=$1; J=${J:-$(nproc)}
P=$DEVKITPRO/devkitA64/bin/aarch64-none-elf-
B=build-$T

if [ $T = switch2 ]; then
  # GLES is only the fallback; RetroArch runs on Vulkan there
  tc=$DEVKITPRO/libounce/cmake/Switch2.cmake; fl=(-DUSE_VULKAN=ON -DUSE_GLES=ON)
else
  tc=$DEVKITPRO/cmake/Switch.cmake
  # libretro-common's nx_glsym.h defines the GL pointers in a header: one copy, ours alone
  fl=(-DUSE_VULKAN=OFF "-DCMAKE_C_FLAGS_RELEASE=-O2 -DNDEBUG -fcommon")
fi
mkdir -p $B
cmake -S . -B $B -DCMAKE_TOOLCHAIN_FILE=$tc -DCMAKE_BUILD_TYPE=Release -DLIBRETRO=ON \
  -DUSE_LUA=OFF -DUSE_BREAKPAD=OFF -DUSE_OPENMP=OFF -DUSE_HOST_LIBZIP=OFF -DENABLE_CTEST=OFF "${fl[@]}" > $B/conf.txt 2>&1 \
  || { tail -30 $B/conf.txt; exit 1; }
cmake --build $B --target flycast_libretro -j$J > $B/log.txt 2>&1 || { grep -E "error|undefined" $B/log.txt | head -20; exit 1; }

cd $B
CORE=$(find . -name 'flycast_libretro_libnx.a' | head -1)
LIBS="flycast-resources.a $(find core -name '*.a')"
${P}ld -r -d --force-group-allocation -o core.o --whole-archive $CORE --no-whole-archive --start-group $LIBS --end-group
${P}nm -g --defined-only core.o | awk '{print $3}' | grep -xE 'retro_(set_(environment|video_refresh|audio_sample|audio_sample_batch|input_poll|input_state|controller_port_device)|init|deinit|api_version|get_(system_info|system_av_info|region|memory_data|memory_size)|reset|run|serialize_size|serialize|unserialize|cheat_reset|cheat_set|load_game|load_game_special|unload_game)' | sort -u > keep.txt
[ $(wc -l < keep.txt) = 25 ] || { echo "expected 25 entry points, got $(wc -l < keep.txt)"; exit 1; }
${P}objcopy --strip-debug --keep-global-symbols=keep.txt core.o
rm -f flycast.a; ${P}gcc-ar rcs flycast.a core.o
