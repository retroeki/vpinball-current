#!/bin/bash
#
# Builds libvpmu.so for Android arm64-v8a: VPMUnleashed's PinMAME for Stern SPIKE 2, Chicago Gaming and
# Pedretti Gaming (https://github.com/VPMUnleashed/vpmu, GPLv3+), with the patches in ./patches.
#
# The library is loaded at run time by plugins/vpmu (dlopen, RTLD_LOCAL), never linked: it exports the same
# Pinmame* C API as libpinmame.so, so the two must not share a symbol scope. See docs/SPIKE2-VPMU.md.
#
# Usage (WSL or Linux, from anywhere):
#    ANDROID_NDK_HOME=/path/to/ndk platforms/vpmu/build-android.sh
#
# Output:
#    third-party/runtime-libs/android-arm64-v8a/libvpmu.so   (unstripped; strip before shipping)
#    third-party/include/vpmu/libpinmame.h                   (the library's own header, for plugins/vpmu)
#
# Sources are kept in external/android-arm64-v8a/Release/vpmu (git clones at the pinned commits). Delete that
# folder to start again from a clean checkout.

set -e

VPMU_REPO=https://github.com/VPMUnleashed/vpmu
VPMU_SHA=309ac55426fafde47658bfa2ce4bbe4851ced102         # VPMU 1.2.17
DYNARMIC_REPO=https://github.com/VPMUnleashed/dynarmic
DYNARMIC_SHA=9b0083fe7188e0fc3c25777dd62df8dc40870389     # branch vpmunleashed, the commit VPMU's README names

: "${ANDROID_NDK_HOME:?set ANDROID_NDK_HOME to the Android NDK (27.2 or newer)}"

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "${SCRIPT_DIR}/../.." && pwd)"
WORK="${REPO_ROOT}/external/android-arm64-v8a/Release/vpmu"
NUM_PROCS=$(nproc 2>/dev/null || echo 4)

mkdir -p "${WORK}"
cd "${WORK}"

# --- sources
if [ ! -d vpmu/.git ]; then
   git clone "${VPMU_REPO}" vpmu
fi
if [ "$(git -C vpmu rev-parse HEAD)" != "${VPMU_SHA}" ]; then
   git -C vpmu fetch origin
   git -C vpmu checkout --detach "${VPMU_SHA}"
fi
for p in "${SCRIPT_DIR}"/patches/*.patch; do
   [ -e "$p" ] || continue
   if git -C vpmu apply --reverse --check "$p" 2>/dev/null; then
      echo "vpmu: $(basename "$p") already applied"
   else
      git -C vpmu apply "$p"
      echo "vpmu: applied $(basename "$p")"
   fi
done

if [ ! -d dynarmic/.git ]; then
   git clone "${DYNARMIC_REPO}" dynarmic
fi
if [ "$(git -C dynarmic rev-parse HEAD)" != "${DYNARMIC_SHA}" ]; then
   git -C dynarmic fetch origin
   git -C dynarmic checkout --detach "${DYNARMIC_SHA}"
fi
git -C dynarmic submodule update --init --recursive

# --- build (only the library: the VPX plugin, the app and the viewer are desktop targets)
# __BIONIC_NO_PAGE_SIZE_MACRO: NDK 27's bionic #defines PAGE_SIZE, which breaks VPMU's own PAGE_SIZE constants
# (spike2_memory.h, cgc_memory.h); VPMU asks the system's page size at run time anyway
# CMAKE_POSITION_INDEPENDENT_CODE: src/cgc's object library is not PIC on its own (its thread_locals then fail to link)
cmake -S vpmu -B build -G Ninja \
   -DPLATFORM=android \
   -DARCH=arm64-v8a \
   -DCMAKE_ANDROID_NDK="${ANDROID_NDK_HOME}" \
   -DCMAKE_BUILD_TYPE=Release \
   -DBUILD_SHARED=ON \
   -DBUILD_STATIC=OFF \
   -DCMAKE_POSITION_INDEPENDENT_CODE=ON \
   -DPINMAME_VPMU=ON \
   -DPINMAME_SPIKE2=ON \
   -DPINMAME_CGC=ON \
   -DSPIKE2_DYNARMIC_DIR="${WORK}/dynarmic" \
   -DCGC_DYNARMIC_DIR="${WORK}/dynarmic" \
   "-DCMAKE_C_FLAGS=-D__BIONIC_NO_PAGE_SIZE_MACRO" \
   "-DCMAKE_CXX_FLAGS=-D__BIONIC_NO_PAGE_SIZE_MACRO" \
   "-DCMAKE_SHARED_LINKER_FLAGS=-Wl,-z,max-page-size=16384 -Wl,-Bsymbolic"
cmake --build build --target pinmame_shared -- -j"${NUM_PROCS}"

LIB="$(find build -name 'libvpmu.so*' -type f | head -1)"
if [ -z "${LIB}" ]; then
   echo "build: no libvpmu.so produced" >&2
   exit 1
fi

mkdir -p "${REPO_ROOT}/third-party/runtime-libs/android-arm64-v8a" "${REPO_ROOT}/third-party/include/vpmu"
cp "${LIB}" "${REPO_ROOT}/third-party/runtime-libs/android-arm64-v8a/libvpmu.so"
cp vpmu/src/libpinmame/libpinmame.h "${REPO_ROOT}/third-party/include/vpmu/libpinmame.h"
echo "libvpmu.so: ${REPO_ROOT}/third-party/runtime-libs/android-arm64-v8a/libvpmu.so"
