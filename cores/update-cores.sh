#!/usr/bin/env bash
# Before a release: move each core's commit in build-cores.sh to the newest one upstream, unless
# the new code touches files our patches change or the patches no longer apply. Those are only
# reported, to look at by hand. Build and test on the consoles after it, as always.
# cores/update-cores.sh [-n] [core...]    -n: report only, change nothing
set -uo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
BC="$HERE/build-cores.sh"
DRY=0
[[ "${1:-}" == -n ]] && { DRY=1; shift; }
WANT=("$@")
TMP="$(mktemp -d)"; trap 'rm -rf "$TMP"' EXIT

# melonDS DS carries melonDS at its own commit, with the JIT patch on it: by hand only
MANUAL=" melonds "

# commits between two, fetching just enough history; "?" if it can't tell
count() { # dir old new
  local since
  since="$(git -C "$1" show -s --format=%cI "$2" 2>/dev/null)" || { echo "?"; return; }
  git -C "$1" fetch -q --shallow-since="$since" origin "$3" 2>/dev/null
  git -C "$1" rev-list --count "$2..$3" 2>/dev/null || echo "?"
}

report=()
say() { report+=("$(printf '%-18s %s' "$1" "$2")"); }

# RetroArch: report only, zeton.c is tied to it
RA_PIN="$(sed -n 's/^RA_COMMIT=//p' "$BC")"
RA_NEW="$(git ls-remote https://github.com/libretro/RetroArch HEAD | cut -f1)"
if ((${#WANT[@]} == 0)); then
  if [[ "$RA_NEW" == "$RA_PIN" ]]; then say RetroArch "up to date"
  else say RetroArch "newer upstream (${RA_NEW:0:7}), by hand only: zeton.c is tied to it"; fi
fi

while IFS='|' read -r name repo _ _ _ pin; do
  if ((${#WANT[@]})) && [[ ! " ${WANT[*]} " == *" $name "* ]]; then continue; fi
  dir="$HERE/src/cores/$name"
  [[ "$name" == melonds ]] && dir="$HERE/src/cores/melondsds"
  new="$(git ls-remote "$repo" HEAD | cut -f1)"
  if [[ -z "$new" ]]; then say "$name" "can't reach $repo"; continue; fi
  if [[ "$new" == "$pin" ]]; then say "$name" "up to date"; continue; fi
  if [[ ! -d "$dir/.git" ]]; then say "$name" "not cloned yet, run build-cores.sh first"; continue; fi
  git -C "$dir" fetch -q --depth 1 origin "$pin" "$new" 2>/dev/null \
    || { say "$name" "can't fetch ${new:0:7}"; continue; }
  n="$(count "$dir" "$pin" "$new")"
  what="$n new commits (${pin:0:7} -> ${new:0:7})"

  if [[ "$MANUAL" == *" $name "* ]]; then say "$name" "$what; by hand only"; continue; fi

  # files the new code changes that our patches change too
  patches=("$HERE/patches/cores/$name"/*.patch)
  [[ -e "${patches[0]}" ]] || patches=()
  changed="$(git -C "$dir" diff --name-only "$pin" "$new")"
  ours="$(cat "${patches[@]}" /dev/null | sed -n 's|^diff --git a/\([^ ]*\) .*|\1|p' | sort -u)"
  both="$(comm -12 <(echo "$changed" | sort -u) <(echo "$ours"))"
  if [[ -n "$both" ]]; then
    say "$name" "$what; NOT moved, it changes our files: $(echo $both)"; continue
  fi

  # our patches on the new code, in a scratch index: the work tree stays as it is
  idx="$TMP/$name.index"; ok=1
  GIT_INDEX_FILE="$idx" git -C "$dir" read-tree "$new"
  for p in "${patches[@]}"; do
    GIT_INDEX_FILE="$idx" git -C "$dir" apply --cached "$p" 2>/dev/null || { ok=0; break; }
  done
  if ((!ok)); then say "$name" "$what; NOT moved, $(basename "$p") doesn't apply"; continue; fi

  # build files changed: still moved, but worth a look if the build fails
  build="$(echo "$changed" | grep -E '(^|/)(Makefile[^/]*|CMakeLists\.txt|[^/]*\.cmake|[^/]*\.mk)$' | head -5)"
  note=""; [[ -n "$build" ]] && note="; build files changed: $(echo $build)"
  if ((DRY)); then say "$name" "$what; would move$note"; continue; fi
  sed -i -E "/^ *(CORES\+=\()?\"$name\|/ s/\|$pin\"/|$new\"/" "$BC"
  say "$name" "$what; moved$note"
done < <(sed -nE 's/^ *(CORES\+=\()?"([^"]*\|[0-9a-f]{40})"\)?$/\2/p' "$BC")

printf '%s\n' "${report[@]}"
((DRY)) || echo "Now build both consoles and test the moved cores before the release."
