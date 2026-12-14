# Cross-compile ZeenkoVNA for ARM Linux from an x86_64 Debian/Ubuntu host.
#
#   tools/build-linux-arm.sh [arm64|armhf] [--package] [--clean]
#
#   arm64   aarch64-linux-gnu  (Raspberry Pi OS 64-bit, Ubuntu/Debian arm64, most SBCs)
#   armhf   arm-linux-gnueabihf (32-bit Raspberry Pi OS, older boards)
#
# The script needs root (run it from a root shell, or prefix with sudo). It does not touch the
# host's installed packages beyond the cross compiler and the host Qt tools: the target Qt 6 and
# libusb libraries are unpacked from .deb files into a private sysroot under /opt.
#
# Results:
#   build-linux-<arch>/ZeenkoVNA            the ARM binary
#   dist-linux/ZeenkoVNA-linux-<arch>.tar.gz  with --package (usr/bin, desktop file, icons)
set -euo pipefail

ARCH="${1:-arm64}"
case "$ARCH" in
    arm64) TRIPLE=aarch64-linux-gnu; PROC=aarch64 ;;
    armhf) TRIPLE=arm-linux-gnueabihf; PROC=arm ;;
    *) echo "usage: $0 [arm64|armhf] [--package] [--clean]" >&2; exit 2 ;;
esac
shift || true
PACKAGE=0
CLEAN=0
for arg in "$@"; do
    case "$arg" in
        --package) PACKAGE=1 ;;
        --clean) CLEAN=1 ;;
        *) echo "unknown option: $arg" >&2; exit 2 ;;
    esac
done

SRC="$(cd "$(dirname "$0")/.." && pwd)"
SYSROOT="/opt/zeenkovna-sysroot-$ARCH"
HOSTQT="/opt/zeenkovna-host-qt"
BUILD="$SRC/build-linux-$ARCH"
STAGE="$SRC/dist-linux/$ARCH"

if [ "$(id -u)" -ne 0 ]; then
    echo "run as root (the sysroot and the cross packages need it)" >&2
    exit 1
fi

echo "== 1/5 apt sources for the target architecture"
export DEBIAN_FRONTEND=noninteractive
# Ubuntu keeps the ARM architectures on ports.ubuntu.com, not on the amd64 archive. Restrict the
# normal entries to amd64 and add a ports entry for the target, so `apt update` stays clean.
MAIN_SOURCES=/etc/apt/sources.list.d/ubuntu.sources
PORTS_SOURCES=/etc/apt/sources.list.d/ubuntu-ports.sources
# Clean up the earlier single-architecture source file emitted by the first script version.
if [ -f /etc/apt/sources.list.d/arm64-ports.sources ]; then
    rm -f /etc/apt/sources.list.d/arm64-ports.sources
fi
if [ -f "$MAIN_SOURCES" ] && ! grep -q '^Architectures: amd64' "$MAIN_SOURCES"; then
    sed -i 's/^Types: deb$/Types: deb\nArchitectures: amd64/' "$MAIN_SOURCES"
fi
cat > "$PORTS_SOURCES" <<EOF
Types: deb
URIs: http://ports.ubuntu.com/ubuntu-ports
Suites: noble noble-updates noble-backports noble-security
Components: main universe restricted multiverse
Architectures: arm64 armhf
Signed-By: /usr/share/keyrings/ubuntu-archive-keyring.gpg
EOF
dpkg --add-architecture arm64
dpkg --add-architecture armhf
apt-get update >/dev/null

echo "== 2/5 cross compiler, host Qt tools and pkg-config"
apt-get install -y --no-install-recommends "g++-$TRIPLE" pkg-config qt6-base-dev-tools file >/dev/null

# Qt's host tools live in /usr/lib/qt6/libexec on Debian/Ubuntu; Qt6HostInfo expects a normal
# prefix (lib/cmake, libexec, bin), so point QT_HOST_PATH at a small prefix of symlinks.
mkdir -p "$HOSTQT/libexec" "$HOSTQT/bin" "$HOSTQT/lib"
for tool in moc rcc uic; do
    ln -sf "/usr/lib/qt6/libexec/$tool" "$HOSTQT/libexec/$tool"
    ln -sf "/usr/lib/qt6/libexec/$tool" "$HOSTQT/bin/$tool"
done
ln -sfn /usr/lib/x86_64-linux-gnu/cmake "$HOSTQT/lib/cmake"

echo "== 3/5 target Qt 6 + libusb dev packages ($ARCH)"
mkdir -p /var/cache/apt-zeenkovna-$ARCH
# Keep the .deb cache between runs: re-downloading the ~120 MB of target packages on every build was
# the slowest step. apt only fetches what is missing from the cache directory.
apt-get install --download-only -y -o Dir::Cache::archives=/var/cache/apt-zeenkovna-$ARCH \
    "qt6-base-dev:$ARCH" "libqt6serialport6-dev:$ARCH" "libusb-1.0-0-dev:$ARCH" \
    "libgl-dev:$ARCH" "libglx-dev:$ARCH" >/dev/null
rm -rf "$SYSROOT"
mkdir -p "$SYSROOT"
for deb in /var/cache/apt-zeenkovna-$ARCH/*.deb; do
    if [ "$(dpkg-deb -f "$deb" Architecture)" = "$ARCH" ]; then
        dpkg-deb -x "$deb" "$SYSROOT"
    fi
done
# These dev packages are already installed in the WSL rootfs, so apt's download-only mode does not
# redownload them. Copy their architecture-matched linker symlinks/pc files into the private sysroot.
if [ "$ARCH" = arm64 ]; then
    GLTRIPLE=aarch64-linux-gnu
else
    GLTRIPLE=arm-linux-gnueabihf
fi
if [ -d "/usr/lib/$GLTRIPLE" ]; then
    for lib in libGL.so libGLX.so libGL.so.1 libGLX.so.0 libGL.so.1.7.0 libGLX.so.0.0.0 \
               libOpenGL.so libOpenGL.so.0 libOpenGL.so.0.0.0; do
        [ ! -e "/usr/lib/$GLTRIPLE/$lib" ] || cp -a "/usr/lib/$GLTRIPLE/$lib" "$SYSROOT/usr/lib/$TRIPLE/"
    done
    mkdir -p "$SYSROOT/usr/lib/$TRIPLE/pkgconfig"
    for pc in gl.pc glx.pc opengl.pc; do
        if [ -f "/usr/lib/$GLTRIPLE/pkgconfig/$pc" ]; then
            sed "s|^prefix=/usr$|prefix=$SYSROOT/usr|" "/usr/lib/$GLTRIPLE/pkgconfig/$pc" \
                > "$SYSROOT/usr/lib/$TRIPLE/pkgconfig/$pc"
        fi
    done
fi
ls "$SYSROOT/usr/lib/$TRIPLE/cmake/Qt6/Qt6Config.cmake" >/dev/null
# Ubuntu is merged-usr (/lib -> usr/lib); dpkg-deb -x only writes usr/*, so add the compatibility
# symlinks — qemu-user and chroot runs need /lib/ld-linux-* inside the sysroot.
[ -e "$SYSROOT/lib" ] || ln -s usr/lib "$SYSROOT/lib"
[ -e "$SYSROOT/bin" ] || ln -s usr/bin "$SYSROOT/bin"
[ -e "$SYSROOT/sbin" ] || ln -s usr/sbin "$SYSROOT/sbin"

echo "== 4/5 configure + build ($TRIPLE, sysroot $SYSROOT)"
if [ "$CLEAN" = 1 ]; then rm -rf "$BUILD"; fi
export ZEENKO_TRIPLE="$TRIPLE"
export ZEENKO_SYSROOT="$SYSROOT"
cmake -S "$SRC" -B "$BUILD" \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_TOOLCHAIN_FILE="$SRC/tools/linux-arm-toolchain.cmake" \
    -DCMAKE_LIBRARY_ARCHITECTURE="$TRIPLE" \
    -DQt6_DIR="$SYSROOT/usr/lib/$TRIPLE/cmake/Qt6" \
    -DCMAKE_PREFIX_PATH="$SYSROOT/usr" \
    -DQT_HOST_PATH="$HOSTQT"
cmake --build "$BUILD" --parallel "$(nproc)"
file "$BUILD/ZeenkoVNA"

echo "== 5/5 package"
if [ "$PACKAGE" = 1 ]; then
    rm -rf "$STAGE"
    install -D -m 0755 "$BUILD/ZeenkoVNA" "$STAGE/usr/bin/ZeenkoVNA"
    install -D -m 0644 "$SRC/packaging/linux/zeenkovna.desktop" "$STAGE/usr/share/applications/zeenkovna.desktop"
    for size in 16 24 32 48 64 128 256; do
        install -D -m 0644 "$SRC/res/zeenkovna-$size.png" "$STAGE/usr/share/icons/hicolor/${size}x${size}/apps/zeenkovna.png"
    done
    OUT="$SRC/dist-linux/ZeenkoVNA-linux-$ARCH.tar.gz"
    tar -czf "$OUT" -C "$STAGE" .
    echo "package: $OUT"
fi
echo "binary: $BUILD/ZeenkoVNA"
