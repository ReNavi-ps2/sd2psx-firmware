#!/bin/sh
# Builds and runs the OpenGate boot test; options go to test_boot.py (--roms DIR, --elf FILE).
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
out=$(mktemp -d "${TMPDIR:-/tmp}/opengate-tests.XXXXXX")
trap 'rm -rf "$out"' EXIT HUP INT TERM
image=ghcr.io/ps2homebrew/ps2homebrew@sha256:f293ffc44ecfb5c4bcad38e4a2dff3134db2daa0d1f92be42765fce3980b97ed
engine=${CONTAINER:-$(command -v docker || command -v podman)}

# The generated files in the repository have to match the sources in ps2_boot.
"$engine" run --rm -v "$root:/src:ro" -v "$out:/out" "$image" sh -euc '
    sh /src/tests/opengate/mcman/build.sh /out/mcman.irx
    mkdir -p /tmp/fw/src/ps2
    cp -R /src/ps2_boot /tmp/fw/
    cp -R /src/src/ps2/card_emu /tmp/fw/src/ps2/
    make -C /tmp/fw/ps2_boot clean > /dev/null
    make -C /tmp/fw/ps2_boot -B > /tmp/log 2>&1 || { tail -40 /tmp/log; exit 1; }
    for file in src/ps2/opengate_boot_irx.inc src/ps2/opengate_builtin_data.inc \
                src/ps2/card_emu/opengate_ecc_layout.h ps2_boot/opengate_mc_boot_irx.inc \
                ps2_boot/opengate_mc_stage2.inc ps2_boot/boot_irx/src/ee_handoff_words.inc; do
        cmp "/src/$file" "/tmp/fw/$file" || { echo "$file is out of date: run make in ps2_boot"; exit 1; }
    done
    echo "generated files match the sources"
'
sh "$root/tests/opengate/host/build.sh" "$out/card.so"
"$out/card.so.log_fd"
python3 "$root/tests/opengate/test_boot.py" --card "$out/card.so" --mcman "$out/mcman.irx" "$@"
