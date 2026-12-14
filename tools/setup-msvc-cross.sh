#!/usr/bin/env bash
# Set up a *real MSVC-ABI* Windows x64 cross build on Linux:
#   clang-cl + lld-link  +  MSVC CRT / Windows SDK (from xwin)  +  Qt 6.10.3 msvc2022_64 kit
#
#   sudo ./tools/setup-msvc-cross.sh
#
# Difference to setup-mingw-cross.sh: MinGW produces a MinGW-ABI exe (libstdc++-6/libgcc DLLs),
# this one produces an exe that imports MSVCP140 / VCRUNTIME140 like the official build-msvc.bat
# output. The compiler is clang, not cl.exe, so the binary is ABI-compatible but not byte-identical.
#
# What it installs (idempotent):
#   1. apt: clang, lld, llvm (llvm-lib/llvm-rc), python3-pip
#   2. /usr/local/bin/clang-cl wrapper + lld-link/llvm-lib/llvm-rc symlinks
#   3. xwin (downloads the VS "Microsoft.VC.14x.CRT" + Windows SDK): /opt/xwin
#      - GitHub is not reachable from every network, so it tries the direct URL and two proxies
#   4. Qt 6.10.3 win64_msvc2022_64 (qtbase + qtserialport) into /opt/Qt
#
# The moc/rcc/uic tools still come from the mingw kit through wine: run setup-mingw-cross.sh first
# (it also prepares the wine prefix and the tool wrappers).
set -euo pipefail

QT_ROOT="${QT_ROOT:-/opt/Qt}"
QT_VERSION="6.10.3"
QT_MIRROR="${QT_MIRROR:-https://mirrors.aliyun.com/qt}"
XWIN_ROOT="${XWIN_ROOT:-/opt/xwin}"
XWIN_VERSION="${XWIN_VERSION:-0.10.0}"
SUDO=""
if [ "$(id -u)" -ne 0 ]; then SUDO="sudo"; fi

echo "== 1/4 clang toolchain =="
$SUDO env DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends \
    clang lld llvm python3-pip unzip
if [ ! -x /usr/local/bin/clang-cl ]; then
    $SUDO sh -c 'printf "#!/bin/sh\nexec /usr/lib/llvm-19/bin/clang --driver-mode=cl \"\$@\"\n" > /usr/local/bin/clang-cl; chmod +x /usr/local/bin/clang-cl'
fi
for t in lld-link llvm-lib llvm-rc llvm-ar llvm-objcopy llvm-mt; do
    if [ -x "/usr/lib/llvm-19/bin/$t" ] && [ ! -e "/usr/local/bin/$t" ]; then
        $SUDO ln -s "/usr/lib/llvm-19/bin/$t" "/usr/local/bin/$t"
    fi
done

echo "== 2/4 xwin $XWIN_VERSION -> $XWIN_ROOT =="
if [ ! -x "$XWIN_ROOT/bin/xwin" ] && [ ! -x /usr/local/bin/xwin ]; then
    TARBALL="xwin-$XWIN_VERSION-x86_64-unknown-linux-musl.tar.gz"
    BASE="https://github.com/Jake-Shadle/xwin/releases/download/$XWIN_VERSION/$TARBALL"
    TMP="$(mktemp -d)"
    ok=0
    for url in "$BASE" "https://gh-proxy.com/$BASE" "https://ghproxy.net/$BASE"; do
        echo "  trying $url"
        if curl -sSL --max-time 300 -o "$TMP/xwin.tgz" "$url" && tar tzf "$TMP/xwin.tgz" >/dev/null 2>&1; then
            ok=1; break
        fi
    done
    [ "$ok" = 1 ] || { echo "could not download xwin (network?)" >&2; exit 1; }
    tar xzf "$TMP/xwin.tgz" -C "$TMP"
    $SUDO install -m755 "$TMP"/xwin-*/xwin /usr/local/bin/xwin
    rm -rf "$TMP"
fi
mkdir -p "$XWIN_ROOT"
[ -w "$XWIN_ROOT" ] || $SUDO chown "$(id -u):$(id -g)" "$XWIN_ROOT"
if [ ! -f "$XWIN_ROOT/crt/lib/x86_64/msvcrt.lib" ]; then
    $SUDO mkdir -p /opt/.xwin-cache
    [ -w /opt/.xwin-cache ] || $SUDO chown "$(id -u):$(id -g)" /opt/.xwin-cache
    # --include-debug-libs: CMake's compiler check compiles with -MDd and links msvcrtd.lib
    # --cache-dir on the same filesystem as --output: xwin renames files out of the cache and
    # would otherwise fail with "Cross-device link".
    xwin --accept-license --cache-dir /opt/.xwin-cache splat --include-debug-libs --output "$XWIN_ROOT"
fi

echo "== 3/4 Qt $QT_VERSION msvc2022_64 kit =="
if ! python3 -c "import aqt" >/dev/null 2>&1; then
    python3 -m pip install --break-system-packages -q -i https://mirrors.aliyun.com/pypi/simple/ aqtinstall
fi
if [ ! -f "$QT_ROOT/$QT_VERSION/msvc2022_64/lib/cmake/Qt6/Qt6Config.cmake" ]; then
    python3 -m aqt install-qt windows desktop "$QT_VERSION" win64_msvc2022_64 -O "$QT_ROOT" \
        --archives qtbase --base "$QT_MIRROR"
fi
if [ ! -d "$QT_ROOT/$QT_VERSION/msvc2022_64/lib/cmake/Qt6SerialPort" ]; then
    python3 -m aqt install-qt windows desktop "$QT_VERSION" win64_msvc2022_64 -O "$QT_ROOT" \
        -m qtserialport --base "$QT_MIRROR"
fi

echo "== 4/4 sanity check =="
if [ ! -x /opt/Qt/6.10.3/mingw_64/bin/moc.exe ]; then
    echo "note: run tools/setup-mingw-cross.sh too - QT_HOST_PATH needs the wine-wrapped moc/rcc/uic"
fi
printf 'int main(){return 0;}\n' > /tmp/msvc-cross-check.cpp
clang-cl --target=x86_64-pc-windows-msvc /nologo \
    "/imsvc$XWIN_ROOT/crt/include" "/imsvc$XWIN_ROOT/sdk/include/ucrt" \
    "/imsvc$XWIN_ROOT/sdk/include/um" "/imsvc$XWIN_ROOT/sdk/include/shared" \
    /c /tmp/msvc-cross-check.cpp /Fo/tmp/msvc-cross-check.obj
lld-link /nologo /SUBSYSTEM:CONSOLE /OUT:/tmp/msvc-cross-check.exe /tmp/msvc-cross-check.obj \
    "/LIBPATH:$XWIN_ROOT/crt/lib/x86_64" "/LIBPATH:$XWIN_ROOT/sdk/lib/um/x86_64" \
    "/LIBPATH:$XWIN_ROOT/sdk/lib/ucrt/x86_64" libcmt.lib libvcruntime.lib kernel32.lib
echo "  clang-cl + lld-link OK"

echo
echo "Build with:"
echo "  cmake -S . -B build-msvc-abix64 -DCMAKE_TOOLCHAIN_FILE=tools/toolchain-msvc-abix64.cmake \\"
echo "        -DCMAKE_BUILD_TYPE=Release -DQT_HOST_PATH=$QT_ROOT/$QT_VERSION/mingw_64"
echo "  cmake --build build-msvc-abix64 --parallel"
