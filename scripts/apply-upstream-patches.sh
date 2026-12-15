#!/usr/bin/env bash
# Check out the commit that each upstream-patches/*.patch is based on and apply the patch.
# usage: scripts/apply-upstream-patches.sh [UNIXNU_CHECKOUT]   (default: ../UniXNU; must be a fresh clone without local changes)
set -euo pipefail
DEV=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
UNI=$(cd "${1:-$DEV/../UniXNU}" && pwd)
one() {   # NAME DIRECTORY
  local patch=$DEV/upstream-patches/$1.patch dir=$2 url base
  url=$(sed -n '1s/.*against \([^ ]*\) @.*/\1/p' "$patch"); base=$(sed -n '1s/.* @ \([0-9a-f]\{40\}\).*/\1/p' "$patch")
  [ -e "$dir/.git" ] || git clone -q "$url" "$dir"
  [ -z "$(git -C "$dir" status --porcelain --ignore-submodules=all --untracked-files=no)" ] || { echo "$dir has local changes: stopped"; exit 1; }
  git -C "$dir" cat-file -e "$base^{commit}" 2>/dev/null || git -C "$dir" fetch -q "$url" "$base"
  git -C "$dir" checkout -q "$base"
  if [ "$1" = UniXNU ]; then git -C "$dir" submodule update -q --init --recursive; fi
  git -C "$dir" apply --whitespace=nowarn "$patch"
  echo "$1: $base + patch"
}
one UniXNU "$UNI"
for n in AdrenoMetal ArmCpu GopFramebuffer SoftwareAES Ath12kWifi; do one $n "$UNI/drivers/$n"; done
one XnuPrelink "$UNI/kits/XnuPrelink"
one QcomDwc3 "$DEV/drivers/QcomDwc3"
