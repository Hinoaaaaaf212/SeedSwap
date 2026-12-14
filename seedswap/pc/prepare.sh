#!/bin/bash
# Prepares a game on the PC so that SeedSwap can put it on HOME without its dumps on the SD card.
#
# usage: prepare.sh <out-dir> <keys-dir> <base dump> [update dump]
#   base dump: .nsp .nsz .xci .xcz, or a .nup (which holds its update; give no update then)
#   keys-dir: holds prod.keys, and optionally title.keys and cmptldr.nso (SD:/switch/seedswap/system/cmptldr.nso
#             from the console, so that Nintendo's per-game patches are applied here instead of on the console)
#
# Afterwards <out-dir>/switch/seedswap/ holds games/<id>/ (the library copy) and prepared/<id>/ (what Add to HOME
# needs from the dumps, a few MB). Copy <out-dir>/switch onto the SD card's root, merging folders. Several games can
# be prepared into the same out-dir. SeedSwap then offers to put each on HOME when it starts.
set -euo pipefail
[ $# -ge 3 ] || { echo "usage: $0 <out-dir> <keys-dir> <base dump> [update dump]" >&2; exit 2; }
HERE="$(cd "$(dirname "$0")" && pwd)"
BIN="${BIN:-$HOME/seedswap-pc-build/seedswap-pc}"
mkdir -p "$1"
OUT="$(cd "$1" && pwd)"
KEYS="$(cd "$2" && pwd)"
BASE="$(realpath "$3")"
UPD="${4:+$(realpath "$4")}"

bash "$HERE/build.sh" >/dev/null

WORK="$OUT/.staging"
rm -rf "$WORK"
mkdir -p "$WORK/switch/seedswap/nsp" "$WORK/switch/seedswap/system"
trap 'rm -rf "$WORK"' EXIT
trap 'exit 130' INT TERM HUP
cp "$KEYS/prod.keys" "$WORK/switch/prod.keys"
[ -f "$KEYS/title.keys" ] && cp "$KEYS/title.keys" "$WORK/switch/title.keys"
[ -f "$KEYS/cmptldr.nso" ] && cp "$KEYS/cmptldr.nso" "$WORK/switch/seedswap/system/cmptldr.nso"

# The dumps are linked in, not copied.
B="/switch/seedswap/nsp/$(basename "$BASE")"; ln -sf "$BASE" "$WORK$B"
U=""
if [ -n "$UPD" ]; then U="/switch/seedswap/nsp/$(basename "$UPD")"; ln -sf "$UPD" "$WORK$U"; fi

LOG="$WORK/prepare.txt"
"$BIN" "$WORK" prepare "$B" ${U:+"$U"} | tee "$LOG"
LINE="$(grep '^PREPARED ' "$LOG" | tail -1)"
[ -n "$LINE" ] || { echo "Not prepared." >&2; exit 1; }
GAME="$(echo "$LINE" | cut -d' ' -f2)"
APP="$(echo "$LINE" | cut -d' ' -f3)"

mkdir -p "$OUT/switch/seedswap/games" "$OUT/switch/seedswap/prepared"
rm -rf "$OUT/switch/seedswap/games/$GAME" "$OUT/switch/seedswap/prepared/$APP"
mv "$WORK/switch/seedswap/games/$GAME" "$OUT/switch/seedswap/games/$GAME"
mv "$WORK/switch/seedswap/prepared/$APP" "$OUT/switch/seedswap/prepared/$APP"
echo
echo "Ready: $OUT/switch/seedswap/games/$GAME and $OUT/switch/seedswap/prepared/$APP"
echo "Copy the 'switch' folder in $OUT onto the SD card's root (merge folders), then open SeedSwap."
