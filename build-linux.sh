#!/usr/bin/env bash
# Build ZeenkoVNA on Linux (x86_64). Everything except the DFU bootloader path is plain Qt, so the
# build only needs the Qt 6 base + serialport development packages.
#
#   Debian / Ubuntu (22.04+):
#       sudo apt install build-essential cmake pkg-config qt6-base-dev libqt6serialport6-dev \
#                        libusb-1.0-0-dev libgl1-mesa-dev
#   Fedora:
#       sudo dnf install gcc-c++ cmake pkgconf-pkg-config qt6-qtbase-devel qt6-qtserialport-devel \
#                        libusb1-devel mesa-libGL-devel
#   Arch:
#       sudo pacman -S base-devel cmake pkgconf qt6-base qt6-serialport libusb mesa
#
# Usage:
#   ./build-linux.sh              # configure + build + run the unit tests
#   ./build-linux.sh --no-tests   # just the binary
#   ./build-linux.sh --install DESTDIR=/tmp/appdir   # staged install (AppImage layout)
#   ./build-linux.sh --package                       # also write ZeenkoVNA-<version>-linux-x86_64.tar.gz
#
# Note: `cmake --install` takes DESTDIR from the environment (not as an argument), so the script
# exports it for the install step.
set -euo pipefail

cd "$(dirname "$0")"
BUILD=build-linux
tests=1
install_args=()
destdir=""
package=0
for arg in "$@"; do
    case "$arg" in
        --no-tests) tests=0 ;;
        --install) install_args=(--install) ;;
        --package) package=1 ;;
        DESTDIR=*) destdir="${arg#DESTDIR=}" ;;
        *) echo "unknown option: $arg" >&2; exit 2 ;;
    esac
done

if ! command -v cmake >/dev/null; then
    echo "cmake not found — install it first (see the header of this script)." >&2
    exit 1
fi
if ! pkg-config --exists Qt6Widgets 2>/dev/null && ! cmake --find-package >/dev/null 2>&1; then
    echo "Qt 6 development packages were not found — see the header of this script." >&2
fi

cmake -S . -B "$BUILD" -DCMAKE_BUILD_TYPE=Release
cmake --build "$BUILD" --parallel "$(nproc)"

if [ "$tests" = 1 ]; then
    ctest --test-dir "$BUILD" --output-on-failure --no-tests=error
fi

echo
echo "binary: $BUILD/ZeenkoVNA"
if [ "$package" = 1 ]; then
    destdir="$PWD/dist-linux/x86_64"
    install_args=(--install)
    rm -rf "$destdir"
fi
if [ ${#install_args[@]} -gt 0 ]; then
    if [ -n "$destdir" ]; then
        DESTDIR="$destdir" cmake --install "$BUILD" --prefix /usr
    else
        cmake --install "$BUILD" --prefix /usr
    fi
fi
if [ "$package" = 1 ]; then
    version="$(sed -n 's/^project(ZeenkoVNA VERSION \([^ ]*\) .*/\1/p' CMakeLists.txt | head -1)"
    tar -czf "ZeenkoVNA-${version}-linux-x86_64.tar.gz" -C "$destdir" .
    echo "package: ZeenkoVNA-${version}-linux-x86_64.tar.gz"
fi
