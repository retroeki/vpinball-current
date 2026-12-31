#!/usr/bin/env bash
# license:GPLv3+
#
# libpinmame_spike1.so: Stern's SPIKE 1 games, from a PinMAME that is much newer than the libpinmame of this fork.
# See plugins/pinmame/PinmameLib.h for how the two are used. Nothing here touches libpinmame, its source or external/.
#
#   ANDROID_NDK=<Linux NDK> platforms/android-arm64-v8a/pinmame-spike1.sh <work folder> [linux]
#
# Leaves the library in <work folder>/android/, ready for third-party/runtime-libs and the app's jniLibs once stripped
# (llvm-strip --strip-unneeded). With "linux" it builds one for this PC instead, for tests/pinmame/test-spike1.cpp.
set -euo pipefail

PINMAME_SPIKE1_SHA=8efd9658d640837e756115aedb728dd23c7f1444

HERE="$(cd "$(dirname "$0")" && pwd)"
WORK="$(mkdir -p "$1" && cd "$1" && pwd)"
TARGET="${2:-android}"
cd "$WORK"

if [ ! -d "pinmame-${PINMAME_SPIKE1_SHA}" ]; then
   curl -sSfL "https://github.com/vpinball/pinmame/archive/${PINMAME_SPIKE1_SHA}.tar.gz" | tar xz
fi
SRC="$WORK/pinmame-${PINMAME_SPIKE1_SHA}"
cp "$SRC/cmake/libpinmame/CMakeLists.txt" "$SRC/CMakeLists.txt"
echo 'set_target_properties(pinmame_shared PROPERTIES OUTPUT_NAME pinmame_spike1)' >> "$SRC/CMakeLists.txt"

# PinmameGetSpike1Scores: the players' scores and the ball, for the matches against another player
if [ ! -f "$SRC/scores.patched" ]; then
   patch -p1 -d "$SRC" < "$HERE/../../plugins/pinmame/spike1-scores.patch"
   touch "$SRC/scores.patched"
fi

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

# Only the C API is exported, and the library binds to its own symbols: libpinmame has the same names
printf '{ global: Pinmame*; local: *; };\n' > exports.map
COMPILE="-ffunction-sections -fdata-sections"
LINK="-Wl,--gc-sections -Wl,-Bsymbolic -Wl,--version-script=$WORK/exports.map"
if [ "$TARGET" = linux ]; then
   PLATFORM_ARGS=(-DPLATFORM=linux -DARCH=x64)
else
   PLATFORM_ARGS=(-DPLATFORM=android -DARCH=arm64-v8a "-DCMAKE_ANDROID_NDK=${ANDROID_NDK:?}")
   LINK="$LINK -Wl,-z,max-page-size=16384"
fi
cmake -S "$SRC" -B "$TARGET" "${PLATFORM_ARGS[@]}" -DBUILD_STATIC=OFF -DCMAKE_BUILD_TYPE=Release \
   "-DCMAKE_C_FLAGS=$COMPILE" "-DCMAKE_CXX_FLAGS=$COMPILE" "-DCMAKE_SHARED_LINKER_FLAGS=$LINK"
cmake --build "$TARGET" --target pinmame_shared -j"$(nproc)"
ls -la "$TARGET"/libpinmame_spike1.so
