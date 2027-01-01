#!/bin/sh
# Builds the card side of the test from the firmware sources. usage: build.sh OUT.so
set -eu
cd "$(dirname -- "$0")/../../.."
inc="-Itests/opengate/host/stubs -Itests/mca/command_stubs -Itests/mca/stubs -Isrc -Isrc/usb -Isrc/ps2 -Isrc/ps2/card_emu -Isrc/ps2/mmceman -Iext/ESP8266SdFatWrapper/include"
# -O1: the firmware shares variables between its cores through volatile only.
${CC:-cc} -std=gnu11 -O1 -g -fPIC -shared -pthread -w ${CFLAGS:-} -DOPENGATE_QUIET -include stdio.h \
    "-Dps2_mmceman_fs_signal_operation=test_signal_operation" $inc -c src/ps2/mmceman/ps2_mmceman_commands.c -o "$1.o"
${CC:-cc} -std=gnu11 -O1 -g -fPIC -shared -pthread -w ${CFLAGS:-} -DOPENGATE_QUIET -include stdio.h $inc \
    tests/opengate/host/card.c src/ps2/card_emu/ps2_mc_commands.c src/ps2/card_emu/ps2_mc_auth.c src/des.c src/ps2/opengate_builtin.c \
    src/ps2/mmceman/ps2_mmceman_fs.c "$1.o" -o "$1"
rm -f "$1.o"
# The log is left out of the library (OPENGATE_QUIET), so it has its own test.
${CC:-cc} -std=gnu11 -O1 -g -w ${CFLAGS:-} -include stdio.h $inc tests/opengate/host/log_fd.c -o "$1.log_fd"
