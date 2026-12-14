#!/bin/bash
# Builds seedswap-prepare.exe: one Windows program, no installer, no WSL. Opened on its own it shows the window;
# given arguments it is the command-line tool (the window runs itself that way to do the work).
# Cross-compiles on Linux/WSL with mingw-w64. Needs: mingw-w64 cmake curl python3-venv (deps.sh fetches the rest).
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
SRC="$HERE/../../source"
DEPS="${DEPS:-$HOME/seedswap-win-deps}"
OUT="${OUT:-$HOME/seedswap-win-build}"
VERSION="${VERSION:-1.7.0}"
CC=x86_64-w64-mingw32-gcc
WINDRES=x86_64-w64-mingw32-windres
[ -f "$DEPS/lib/libjson-c.a" ] && [ -f "$DEPS/fonts.c" ] || bash "$HERE/deps.sh"
mkdir -p "$OUT"
CF="-std=gnu11 -O2 -Wall -Wno-format-truncation -Wno-format -D_POSIX_THREAD_SAFE_FUNCTIONS -D__USE_MINGW_ANSI_STDIO=1 \
 -DADD_TO_HOME=1 -DSEEDSWAP_PC -DSEEDSWAP_VERSION=\"$VERSION\" -DUNICODE -D_UNICODE -I$DEPS/include"
SOURCES="slim ui model util gfx nsp font_data compat_game crypto dlcpkg dumpcheck users aoc dlc_game ncz pkg stage fixes compat_words convert mods hosts klfs home vfs_split wb nup nupkg titleinfo stand"
OBJS=()
build() { # src obj extra-flags...
  local s="$1" o="$2"; shift 2
  if [ ! -f "$o" ] || [ "$s" -nt "$o" ] || [ "$HERE/build_win.sh" -nt "$o" ] ||
     [ -n "$(find "$SRC" "$HERE/.." -maxdepth 2 -name '*.h' -newer "$o" -print -quit)" ]; then
    $CC $CF "$@" -c "$s" -o "$o"
  fi
  OBJS+=("$o")
}
for s in $SOURCES; do build "$SRC/$s.c" "$OUT/$s.o"; done
for s in a64 nsofile cmpt compat; do build "$SRC/compat/$s.c" "$OUT/compat_$s.o" -O3; done
build "$SRC/stb_impl.c" "$OUT/stb_impl.o" -w
build "$SRC/zbic.c" "$OUT/zbic.o" -w
build "$HERE/plat_win.c" "$OUT/plat_win.o"
build "$HERE/../standin_stub.c" "$OUT/standin_stub.o"
build "$HERE/../pc_main.c" "$OUT/pc_main.o" -DPC_NO_MAIN
build "$DEPS/fonts.c" "$OUT/fonts.o" -w
build "$HERE/gui.c" "$OUT/gui.o" -I"$SRC" -I"$HERE/.."
# Resources: icon, manifest, version info.
if [ ! -f "$OUT/icon.ico" ] || [ "$SRC/../assets/icon.jpg" -nt "$OUT/icon.ico" ] || [ "$HERE/make_icon.c" -nt "$OUT/icon.ico" ]; then
  gcc -O1 -w "$HERE/make_icon.c" -o "$OUT/make_icon" -lm && "$OUT/make_icon" "$SRC/../assets/icon.jpg" "$OUT/icon.ico"
fi
cp "$SRC/../assets/icon.jpg" "$OUT/icon.jpg"
cp "$HERE/app.manifest" "$OUT/app.manifest"
sed "s/@VERSION@/$VERSION/g; s/@VERSION_COMMAS@/$(echo "$VERSION" | sed 's/[^0-9.].*//; s/\./,/g'),0/" "$HERE/app.rc" > "$OUT/app.rc"
(cd "$OUT" && $WINDRES app.rc -O coff -o app.res.o)
$CC -mwindows -municode -static -s "${OBJS[@]}" "$OUT/app.res.o" -L"$DEPS/lib" -lzstd -lz -ljson-c \
  -lgdi32 -lmsimg32 -lcomdlg32 -lole32 -lshell32 -lshlwapi -luuid -ldwmapi -luxtheme -lm -o "$OUT/seedswap-prepare.exe"
echo "built $OUT/seedswap-prepare.exe"
