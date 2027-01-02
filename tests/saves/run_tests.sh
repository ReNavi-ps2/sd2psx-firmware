#!/bin/sh
# Reads generated PS1 and PS2 cards with the save browser code.
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
out=$(mktemp -d "${TMPDIR:-/tmp}/saves-tests.XXXXXX")
trap 'rm -rf "$out"' EXIT HUP INT TERM
python3 -I "$root/tests/saves/make_cards.py" "$out"
${CC:-cc} -std=gnu11 -Wall -Wextra -Werror -g -fsanitize=address,undefined -I"$root/src/gui" \
    "$root/src/gui/card_saves.c" "$root/tests/saves/test_saves.c" -o "$out/test"
"$out/test" "$out"
