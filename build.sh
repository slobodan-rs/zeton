#!/usr/bin/env bash
# ./build.sh <project> [switch1|switch2|both|pc|clean]
# ./build.sh image
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
IMAGE=switch-dev:latest

# own podman storage, the global config is broken
S="$HERE/.podman"
# podman won't start after a reboot until run/ and tmp/ are cleared
BOOT="$(cat /proc/sys/kernel/random/boot_id 2>/dev/null || true)"
if [[ -n "$BOOT" && "$(cat "$S/boot_id" 2>/dev/null)" != "$BOOT" ]]; then
  rm -rf "$S/run" "$S/tmp"
  mkdir -p "$S"; echo "$BOOT" > "$S/boot_id"
fi
mkdir -p "$S/root" "$S/run" "$S/tmp"; chmod 700 "$S/run"
P=(podman --root "$S/root" --runroot "$S/run" --tmpdir "$S/tmp")

if [[ "${1:-}" == "image" ]]; then
  "${P[@]}" build -t "$IMAGE" -f "$HERE/Containerfile" "$HERE"; exit
fi

PROJ="$(cd "${1:?project dir}" && pwd)"; TARGET="${2:-both}"
[[ "$TARGET" == pc ]] || "${P[@]}" image exists "$IMAGE" || "${P[@]}" build -t "$IMAGE" -f "$HERE/Containerfile" "$HERE"
run() { "${P[@]}" run --rm -v "$PROJ":/src:Z -w /src "$IMAGE" bash -lc "$*"; }
name="$(basename "$PROJ")"
mkdir -p "$PROJ/out"

build() {
  local flag=""; [[ $1 == switch2 ]] && flag="SWITCH2=1"
  run "make clean >/dev/null && make -j\$(nproc) $flag"
  cp "$PROJ/$name.nro" "$PROJ/out/$name-$1.nro"
  echo ">> $PROJ/out/$name-$1.nro"
}
build_pc() {
  "${P[@]}" image exists switch-dev-pc:latest || "${P[@]}" build -t switch-dev-pc:latest -f "$HERE/Containerfile.pc" "$HERE"
  "${P[@]}" run --rm -v "$PROJ":/src:Z -w /src switch-dev-pc:latest bash -lc '
    make -f Makefile.pc && mkdir -p pc/lib &&
    for so in $(ldd pc/*-pc | awk "/=>/{print \$3}"); do
      case "$so" in /src/*) ;; *libSDL2_*) cp -L "$so" pc/lib/ ;; esac
    done'
  echo ">> $PROJ/pc/  (run ./run-pc.sh in the project)"
}
case "$TARGET" in
  pc) build_pc ;;
  switch1|switch2) build "$TARGET" ;;
  both) build switch1; build switch2 ;;
  clean) run "make clean" ;;
esac
