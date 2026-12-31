#!/usr/bin/env bash
# license:GPLv3+
#
# libpinmame_spike1.dylib for iPhone (or the simulator): Stern's SPIKE 1 games, from a PinMAME that is much newer than the
# libpinmame of this fork. The same recipe as platforms/android-arm64-v8a/pinmame-spike1.sh, with Apple's linker.
# See plugins/pinmame/PinmameLib.h for how the two are used. Nothing here touches libpinmame, its source or its build.
#
#   platforms/ios-arm64/pinmame-spike1.sh [ios-arm64|ios-simulator-arm64]
#
# Leaves the library in build/<platform>/, beside libvpinball.dylib. The app has to carry it as
# pinmame_spike1.framework, which PinmameLib.cpp opens when a table asks for one of its games.
# It is dynamic on purpose: linked into the engine, its names would meet those of libpinmame.
set -euo pipefail

PINMAME_SPIKE1_SHA=8efd9658d640837e756115aedb728dd23c7f1444   # the same as Android's

BUILD="${1:-ios-arm64}"
case "$BUILD" in
   ios-arm64) PLATFORM=ios ;;
   ios-simulator-arm64) PLATFORM=ios-simulator ;;
   *) echo "usage: $0 [ios-arm64|ios-simulator-arm64]" >&2; exit 1 ;;
esac

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
WORK="$ROOT/external/$BUILD/Release/pinmame-spike1"
OUT="$ROOT/build/$BUILD/libpinmame_spike1.dylib"
mkdir -p "$WORK" "$ROOT/build/$BUILD"
cd "$WORK"

# Built already, by this very script? Then there is nothing to do.
EXPECTED="$(shasum -a 256 "$ROOT/platforms/ios-arm64/pinmame-spike1.sh" | cut -c1-16)"
if [ -f "$OUT" ] && [ "$(cat cache.txt 2>/dev/null)" = "$EXPECTED" ]; then
   echo "libpinmame_spike1.dylib is up to date"
   exit 0
fi

SRC="$WORK/pinmame-$PINMAME_SPIKE1_SHA"
if [ ! -d "$SRC" ]; then
   rm -rf unpack && mkdir unpack
   curl -sSfL "https://github.com/vpinball/pinmame/archive/$PINMAME_SPIKE1_SHA.tar.gz" | tar xz -C unpack
   mv "unpack/pinmame-$PINMAME_SPIKE1_SHA" "$SRC" && rmdir unpack
fi
cp "$SRC/cmake/libpinmame/CMakeLists.txt" "$SRC/CMakeLists.txt"
echo 'set_target_properties(pinmame_shared PROPERTIES OUTPUT_NAME pinmame_spike1)' >> "$SRC/CMakeLists.txt"

# Only the SPIKE 1 games stay in the list of drivers: the linker then drops everything that they do not use
[ -f "$SRC/driver.c.orig" ] || cp "$SRC/src/wpc/driver.c" "$SRC/driver.c.orig"
python3 -I - "$SRC/driver.c.orig" "$SRC/src/wpc/driver.c" <<'PY'
import sys
source = open(sys.argv[1], encoding='latin-1').read()
marker = '#else /* DRIVER_RECURSIVE */'
head, body = source.split(marker, 1)
start = body.index('#if HAS_SPIKE1')
end = body.index('#endif', start) + len('#endif')
open(sys.argv[2], 'w', encoding='latin-1').write(head + marker + '\n' + body[start:end] + '\n#endif /* DRIVER_RECURSIVE */\n')
PY

# Only the C API is exported. What the library calls inside itself is bound as it is linked (two-level namespace),
# so the same names in libpinmame do not matter; -dead_strip is in PinMAME's own CMakeLists.
printf '_Pinmame*\n' > exports.txt
cmake -S "$SRC" -B build -DPLATFORM="$PLATFORM" -DARCH=arm64 -DBUILD_STATIC=OFF -DCMAKE_BUILD_TYPE=Release \
   "-DCMAKE_SHARED_LINKER_FLAGS=-Wl,-exported_symbols_list,$WORK/exports.txt"
cmake --build build --target pinmame_shared -- -j"${JOBS:-$(sysctl -n hw.ncpu)}"

cp build/libpinmame_spike1.dylib "$OUT"
echo "$EXPECTED" > cache.txt
ls -la "$OUT"
