#!/usr/bin/env bash
# Build ZeenkoVNA-<version>-x86_64.AppImage from the build-linux tree.
#
#   ./build-linux.sh        # build + unit tests first (or use --no-tests)
#   ./tools/make-appimage.sh
#
# Needs: Qt 6 development files, qmake6, libusb-1.0, mksquashfs (squashfs-tools), curl.
# linuxdeploy, its Qt plugin and the AppImage type2 runtime are downloaded into .appimage-tools/ on
# first use. Set GH_PROXY=https://gh-proxy.com to fetch through a mirror.
set -euo pipefail

cd "$(dirname "$0")/.."
version="$(sed -n 's/^project(ZeenkoVNA VERSION \([^ ]*\) .*/\1/p' CMakeLists.txt | head -1)"
[ -n "$version" ] || { echo "cannot read the project version from CMakeLists.txt" >&2; exit 1; }
build="${BUILD:-build-linux}"
[ -x "$build/ZeenkoVNA" ] || ./build-linux.sh --no-tests

tools="$PWD/.appimage-tools"
mkdir -p "$tools"
proxy="${GH_PROXY:-}"
if [ -n "$proxy" ]; then proxy="${proxy%/}/"; fi
fetch() {
    local url="$1" dest="$2"
    if [ ! -s "$dest" ]; then
        echo "downloading $(basename "$dest")"
        local src="$url"
        if [ -n "$proxy" ]; then src="${proxy}$url"; fi
        curl -fL --retry 3 --max-time 900 "$src" -o "$dest.part"
        mv "$dest.part" "$dest"   # only a complete download becomes a cache hit
        chmod +x "$dest" 2>/dev/null || true
    fi
}
fetch "https://github.com/linuxdeploy/linuxdeploy/releases/download/continuous/linuxdeploy-x86_64.AppImage" "$tools/linuxdeploy-x86_64.AppImage"
fetch "https://github.com/linuxdeploy/linuxdeploy-plugin-qt/releases/download/continuous/linuxdeploy-plugin-qt-x86_64.AppImage" "$tools/linuxdeploy-plugin-qt-x86_64.AppImage"
fetch "https://github.com/AppImage/type2-runtime/releases/download/continuous/runtime-x86_64" "$tools/runtime-x86_64"

qmake="${QMAKE:-$(command -v qmake6 || command -v qmake || true)}"
if [ -z "$qmake" ]; then
    for q in /usr/lib/qt6/bin/qmake6 /usr/lib/x86_64-linux-gnu/qt6/bin/qmake6; do
        if [ -x "$q" ]; then qmake="$q"; break; fi
    done
fi
[ -n "$qmake" ] || { echo "qmake6 not found (install qt6-base-dev-tools)" >&2; exit 1; }
command -v mksquashfs >/dev/null || { echo "mksquashfs not found (install squashfs-tools)" >&2; exit 1; }

libusb="$(ldd "$build/ZeenkoVNA" | awk '/libusb-1\.0/{print $3; exit}')"
[ -n "$libusb" ] || { echo "the binary is not linked against libusb-1.0" >&2; exit 1; }

# linuxdeploy takes the icon name from the file name; it must match Icon= in the desktop file.
cp res/zeenkovna-256.png "$tools/zeenkovna.png"

appdir="$PWD/dist-appimage/ZeenkoVNA.AppDir"
rm -rf "$PWD/dist-appimage"
mkdir -p "$PWD/dist-appimage"
export PATH="$tools:$PATH"
export QMAKE="$qmake"
export APPIMAGE_EXTRACT_AND_RUN=1   # no FUSE needed for linuxdeploy itself
"$tools/linuxdeploy-x86_64.AppImage" --appdir "$appdir" --plugin qt \
    --executable "$build/ZeenkoVNA" \
    --desktop-file packaging/linux/zeenkovna.desktop \
    --icon-file "$tools/zeenkovna.png" \
    --library "$libusb"

# The AppImage catalog test requires .DirIcon (a PNG) at the AppDir root. appimagetool would create
# it from <Icon>.png, but this script builds the squashfs itself, so copy the icon explicitly.
cp "$tools/zeenkovna.png" "$appdir/.DirIcon"

# Headless (offscreen/minimal) platform plugins, for tests and servers; the Qt plugin deploys xcb.
plugdir="$("$qmake" -query QT_INSTALL_PLUGINS 2>/dev/null || true)"
for p in libqoffscreen.so libqminimal.so; do
    if [ -f "$plugdir/platforms/$p" ]; then
        cp "$plugdir/platforms/$p" "$appdir/usr/plugins/platforms/"
    fi
done

sqfs="$tools/app.sqfs"
rm -f "$sqfs"
mksquashfs "$appdir" "$sqfs" -root-owned -noappend -comp zstd -b 131072 -quiet
cat "$tools/runtime-x86_64" "$sqfs" > "ZeenkoVNA-${version}-x86_64.AppImage"
chmod +x "ZeenkoVNA-${version}-x86_64.AppImage"
echo "appimage: ZeenkoVNA-${version}-x86_64.AppImage"
