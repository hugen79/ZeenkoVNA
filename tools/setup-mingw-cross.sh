#!/usr/bin/env bash
# Set up the Windows x64 cross build on Linux (MinGW-w64 + Qt 6.10.3 mingw_64 kit).
#
#   sudo ./tools/setup-mingw-cross.sh        # or run as a user that can sudo
#
# What it does (idempotent, skips what is already there):
#   1. apt: mingw-w64, wine64, clang/lld (kept for reference), python3-pip
#   2. wine wrapper + binfmt_misc registration so PE binaries can be executed directly
#   3. aqtinstall (pip) + Qt 6.10.3 win64_mingw (qtbase, qtserialport) in /opt/Qt
#   4. wrapper scripts in front of the Qt tools (moc/rcc/uic/cmake_automoc_parser): Qt's
#      -h/--version output hangs under wine, so the wrappers answer those flags and forward
#      everything else to wine
#
# The Qt kit location can be changed with QT_ROOT (default /opt/Qt).
# Requires network access to an apt mirror and to a Qt mirror (mirrors.aliyun.com/qt is used; set
# QT_MIRROR to override, or use https://download.qt.io).
set -euo pipefail

QT_ROOT="${QT_ROOT:-/opt/Qt}"
QT_VERSION="6.10.3"
QT_MIRROR="${QT_MIRROR:-https://mirrors.aliyun.com/qt}"
RUN_USER="${SUDO_USER:-$(id -un)}"
RUN_HOME="$(getent passwd "$RUN_USER" | cut -d: -f6)"
WINE_PREFIX="${WINE_PREFIX:-$RUN_HOME/.wine-qt}"
SUDO=""
if [ "$(id -u)" -ne 0 ]; then SUDO="sudo"; fi

echo "== 1/4 packages =="
$SUDO env DEBIAN_FRONTEND=noninteractive apt-get update -qq
$SUDO env DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends \
    mingw-w64 wine64 python3-pip

echo "== 2/4 wine wrapper + binfmt =="
if [ ! -x /usr/local/bin/wine ]; then
    $SUDO tee /usr/local/bin/wine >/dev/null <<EOF
#!/bin/sh
export WINEARCH=win64
export WINEPREFIX="\${WINEPREFIX:-$WINE_PREFIX}"
export WINEDEBUG="\${WINEDEBUG:--all}"
export WINEDLLOVERRIDES="mscoree,mshtml="
exec /usr/lib/wine/wine64 "\$@"
EOF
    $SUDO chmod +x /usr/local/bin/wine
fi
if [ ! -e /proc/sys/fs/binfmt_misc/wine ]; then
    $SUDO sh -c 'echo ":wine:M::MZ::/usr/local/bin/wine:" > /proc/sys/fs/binfmt_misc/register'
fi

echo "== 3/4 Qt $QT_VERSION mingw kit -> $QT_ROOT =="
if ! python3 -c "import aqt" >/dev/null 2>&1; then
    python3 -m pip install --break-system-packages -q -i https://mirrors.aliyun.com/pypi/simple/ aqtinstall
fi
$SUDO mkdir -p "$QT_ROOT"
[ -w "$QT_ROOT" ] || $SUDO chown "$(id -u):$(id -g)" "$QT_ROOT"
if [ ! -f "$QT_ROOT/$QT_VERSION/mingw_64/lib/cmake/Qt6/Qt6Config.cmake" ]; then
    python3 -m aqt install-qt windows desktop "$QT_VERSION" win64_mingw -O "$QT_ROOT" \
        --archives qtbase --base "$QT_MIRROR"
    python3 -m aqt install-qt windows desktop "$QT_VERSION" win64_mingw -O "$QT_ROOT" \
        -m qtserialport --base "$QT_MIRROR"
fi

echo "== 4/4 tool wrappers (wine) =="
K="$QT_ROOT/$QT_VERSION/mingw_64"
WINE_BIN="$(command -v wine64 || echo /usr/lib/wine/wine64)"
for t in rcc moc uic cmake_automoc_parser; do
    # The first run moves the real exe aside; later runs only refresh the wrapper.
    if [ ! -f "$K/bin/$t-real.exe" ]; then
        mv "$K/bin/$t.exe" "$K/bin/$t-real.exe"
    fi
    cat > "$K/bin/$t.exe" <<EOF
#!/bin/sh
# Runs the Qt $QT_VERSION Windows tool through wine. Help/version flags are answered here because
# the real binaries hang under wine when printing usage.
for a in "\$@"; do
  case "\$a" in -h|--help|-help|--version|-v) echo "$t $QT_VERSION"; exit 0;; esac
done
export WINEARCH=win64 WINEPREFIX="\${WINEPREFIX:-$WINE_PREFIX}" WINEDEBUG="\${WINEDEBUG:--all}"
export WINEDLLOVERRIDES="mscoree,mshtml="
exec "$WINE_BIN" "$K/bin/$t-real.exe" "\$@"
EOF
    chmod +x "$K/bin/$t.exe"
done

echo
echo "Done. Build with:"
echo "  cmake -S . -B build-mingw-x64 -DCMAKE_TOOLCHAIN_FILE=tools/toolchain-mingw-x64.cmake \\"
echo "        -DCMAKE_BUILD_TYPE=Release -DQT_HOST_PATH=$K"
echo "  cmake --build build-mingw-x64 --parallel"
echo "Tests (optional, under wine):"
echo "  WINEPATH='Z:$(echo "$K/bin" | sed 's|/|\\|g')' wine build-mingw-x64/tst_core.exe"
