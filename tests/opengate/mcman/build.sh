#!/bin/sh
# Builds mcman.irx of ps2sdk with the cache layout and the ECC bug of the boot
# ROM XMCMAN. Runs inside ghcr.io/ps2homebrew/ps2homebrew.
# usage: build.sh OUT.irx
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
rev=88b94d2e9f33ac94eaa78cff827dcd7b7502bb8c
src=$(mktemp -d)
trap 'rm -rf "$src"' EXIT
git init -q "$src"
for try in 1 2 3 4 5; do
    git -C "$src" fetch -q --depth 1 https://github.com/ps2dev/ps2sdk "$rev" && break
    [ "$try" != 5 ] || exit 1
    sleep $((try * 5))
done
git -C "$src" -c advice.detachedHead=false checkout -q FETCH_HEAD
python3 "$here/patch.py" "$src/iop/memorycard/mcman"
cp "$here/sony_layout.S" "$src/iop/memorycard/mcman/src/"
make -C "$src/iop/memorycard/mcman" PS2SDKSRC="$src" > "$src/log" 2>&1 || { tail -40 "$src/log"; exit 1; }
cp "$src/iop/memorycard/mcman/irx/mcman.irx" "$1"
