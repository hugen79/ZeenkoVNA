#!/usr/bin/env bash
# Build the *size-optimized* Windows x64 package: clang-cl + MSVC ABI + Qt msvc2022_64,
# compiled with -Os, function/data sections and thin LTO, linked with /OPT:REF /OPT:ICF.
#
#   ./tools/build-win64-size.sh            # configure + build
#   ./tools/build-win64-size.sh --package  # ... and ship dist-msvc-cross-size as ZeenkoVNA-<version>-win64.7z
#
# Needs tools/setup-msvc-cross.sh + tools/setup-mingw-cross.sh to have been run once.
# Size result on this tree (2026-12-14): exe 2,840,064 bytes vs 3,181,568 plain Release.
set -euo pipefail
cd "$(dirname "$0")/.."
version="$(sed -n 's/^project(ZeenkoVNA VERSION \([^ ]*\) .*/\1/p' CMakeLists.txt | head -1)"
[ -n "$version" ] || { echo "cannot read the project version from CMakeLists.txt" >&2; exit 1; }

QT_HOST_PATH="${QT_HOST_PATH:-/opt/Qt/6.10.3/mingw_64}"
BUILD=build-msvc-abix64-size
CXX_FLAGS="-Os /Ob1 /DNDEBUG -ffunction-sections -fdata-sections -flto=thin"
LD_FLAGS="/INCREMENTAL:NO /OPT:REF /OPT:ICF"

# Re-configuring an existing clang-cl build directory trips over stale autogen depfiles
# ("multiple target patterns" in compiler_depend.make), so always start from a clean tree.
rm -rf "$BUILD"
cmake -S . -B "$BUILD" -G "Unix Makefiles" \
    -DCMAKE_TOOLCHAIN_FILE=tools/toolchain-msvc-abix64.cmake \
    -DCMAKE_BUILD_TYPE=Release \
    -DQT_HOST_PATH="$QT_HOST_PATH" \
    -DCMAKE_CXX_FLAGS_RELEASE="$CXX_FLAGS" \
    -DCMAKE_C_FLAGS_RELEASE="$CXX_FLAGS" \
    -DCMAKE_EXE_LINKER_FLAGS_RELEASE="$LD_FLAGS"
cmake --build "$BUILD" --parallel "$(nproc)"

echo
echo "exe: $BUILD/ZeenkoVNA.exe ($(stat -c%s "$BUILD/ZeenkoVNA.exe") bytes)"

if [ "${1:-}" = "--package" ]; then
    K="${QT_DIR:-/opt/Qt/6.10.3/msvc2022_64}"
    OUT=dist-msvc-cross-size
    rm -rf "$OUT"
    mkdir -p "$OUT/platforms" "$OUT/styles"
    cp "$BUILD/ZeenkoVNA.exe" "$OUT/"
    cp "$K/bin/Qt6Core.dll" "$K/bin/Qt6Gui.dll" "$K/bin/Qt6Widgets.dll" "$K/bin/Qt6SerialPort.dll" "$OUT/"
    cp "$K/plugins/platforms/qwindows.dll" "$OUT/platforms/"
    cp "$K/plugins/styles/qmodernwindowsstyle.dll" "$OUT/styles/"
    # The Visual C++ runtime DLLs are not part of this repository. Point VCRT_DIR at a directory
    # with them (concrt140.dll, msvcp140*.dll, vcruntime140*.dll, icuuc.dll - e.g. copied from an
    # existing Windows package or installed with the "Microsoft Visual C++ 2015-2022 Redistributable").
    VCRT_DIR="${VCRT_DIR:-/opt/msvc-runtime}"
    for f in concrt140.dll msvcp140.dll msvcp140_1.dll msvcp140_2.dll vcruntime140.dll vcruntime140_1.dll icuuc.dll; do
        if [ ! -f "$VCRT_DIR/$f" ]; then
            echo "missing $VCRT_DIR/$f - set VCRT_DIR to a folder containing the Visual C++ runtime DLLs" >&2
            exit 1
        fi
        cp "$VCRT_DIR/$f" "$OUT/"
    done
    # 7z instead of zip: 8.5 MB vs 13 MB for the same files (Qt DLLs compress much better with LZMA2).
    rm -f "ZeenkoVNA-${version}-win64.7z"
    (cd "$OUT" && 7z a -t7z -mx=9 -m0=lzma2 "../ZeenkoVNA-${version}-win64.7z" . >/dev/null)
    echo "7z: ZeenkoVNA-${version}-win64.7z ($(stat -c%s "ZeenkoVNA-${version}-win64.7z") bytes)"
fi
