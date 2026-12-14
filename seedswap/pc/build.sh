#!/bin/bash
# Builds seedswap-pc on Linux/WSL. Needs: build-essential libzstd-dev zlib1g-dev libjson-c-dev libssl-dev
set -e
HERE="$(cd "$(dirname "$0")" && pwd)"
SRC="$HERE/../source"
OUT="${OUT:-$HOME/seedswap-pc-build}"
mkdir -p "$OUT"
CF="-std=gnu11 -O2 -g -Wall -Wno-format-truncation -DADD_TO_HOME=1 -DSEEDSWAP_PC -DSEEDSWAP_VERSION=\"1.7.0-pc\""
SOURCES="slim ui model util gfx nsp plat_host font_data compat_game crypto dlcpkg dumpcheck users aoc dlc_game ncz pkg stage fixes compat_words convert mods hosts klfs home vfs_split wb nup nupkg titleinfo stand"
OBJS=()
for s in $SOURCES; do
  if [ ! -f "$OUT/$s.o" ] || [ "$SRC/$s.c" -nt "$OUT/$s.o" ]; then gcc $CF -c "$SRC/$s.c" -o "$OUT/$s.o"; fi
  OBJS+=("$OUT/$s.o")
done
for s in a64 nsofile cmpt compat; do
  if [ ! -f "$OUT/compat_$s.o" ]; then gcc $CF -O3 -c "$SRC/compat/$s.c" -o "$OUT/compat_$s.o"; fi
  OBJS+=("$OUT/compat_$s.o")
done
[ -f "$OUT/stb_impl.o" ] || gcc $CF -w -c "$SRC/stb_impl.c" -o "$OUT/stb_impl.o"
[ -f "$OUT/zbic.o" ] || gcc $CF -w -c "$SRC/zbic.c" -o "$OUT/zbic.o"
OBJS+=("$OUT/stb_impl.o" "$OUT/zbic.o")
gcc $CF -c "$HERE/pc_main.c" -o "$OUT/pc_main.o"
gcc $CF -c "$HERE/standin_stub.c" -o "$OUT/standin_stub.o"
gcc "$OUT/pc_main.o" "$OUT/standin_stub.o" "${OBJS[@]}" -lzstd -lz -ljson-c -lcrypto -lpthread -lm -o "$OUT/seedswap-pc"
echo "built $OUT/seedswap-pc"
if [ -n "${WITH_UI:-}" ]; then
  # SeedSwap's own UI on the PC preview platform (plat_host.c), driven by SEEDSWAP_SCRIPT; for testing.
  gcc $CF -c "$SRC/main.c" -o "$OUT/main.o"
  gcc "$OUT/main.o" "$OUT/standin_stub.o" "${OBJS[@]}" -lzstd -lz -ljson-c -lcrypto -lpthread -lm -o "$OUT/seedswap-ui"
  echo "built $OUT/seedswap-ui"
fi
