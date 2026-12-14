# CMake toolchain for cross-compiling ZeenkoVNA for ARM Linux.
#
# Used by tools/build-linux-arm.sh, which exports the two variables this file needs (they are read
# from the environment because CMake re-includes the toolchain file inside try_compile projects,
# which do not inherit -D cache entries):
#
#   export ZEENKO_TRIPLE=aarch64-linux-gnu      # or arm-linux-gnueabihf
#   export ZEENKO_SYSROOT=/opt/zeenkovna-sysroot-arm64
#   cmake -S . -B build-linux-arm64 \
#         -DCMAKE_TOOLCHAIN_FILE=tools/linux-arm-toolchain.cmake \
#         -DCMAKE_PREFIX_PATH=$ZEENKO_SYSROOT/usr -DQT_HOST_PATH=/opt/zeenkovna-host-qt
#
# ZEENKO_SYSROOT is the directory the target Qt packages were unpacked into (headers, libraries and
# .pc files); ZEENKO_TRIPLE is the Debian cross prefix (aarch64-linux-gnu or arm-linux-gnueabihf).

set(ZEENKO_TRIPLE "$ENV{ZEENKO_TRIPLE}")
set(ZEENKO_SYSROOT "$ENV{ZEENKO_SYSROOT}")
if(NOT ZEENKO_TRIPLE OR NOT ZEENKO_SYSROOT)
    message(FATAL_ERROR
        "Export ZEENKO_TRIPLE=<triple> and ZEENKO_SYSROOT=<sysroot> before configuring "
        "(see tools/build-linux-arm.sh).")
endif()

set(CMAKE_SYSTEM_NAME Linux)
if(ZEENKO_TRIPLE MATCHES "^aarch64")
    set(CMAKE_SYSTEM_PROCESSOR aarch64)
else()
    set(CMAKE_SYSTEM_PROCESSOR arm)
endif()

set(CMAKE_C_COMPILER   ${ZEENKO_TRIPLE}-gcc)
set(CMAKE_CXX_COMPILER ${ZEENKO_TRIPLE}-g++)

# Headers/libraries only from the sysroot (plus the cross compiler's own libc), programs (moc,
# rcc, ...) from the host — QT_HOST_PATH provides those.
set(CMAKE_FIND_ROOT_PATH ${ZEENKO_SYSROOT} /usr/${ZEENKO_TRIPLE})
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)

# pkg-config (libusb-1.0 for the DFU updater) must talk about the sysroot, not the host.
set(ENV{PKG_CONFIG_SYSROOT_DIR} "${ZEENKO_SYSROOT}")
set(ENV{PKG_CONFIG_LIBDIR}
    "${ZEENKO_SYSROOT}/usr/lib/${ZEENKO_TRIPLE}/pkgconfig:${ZEENKO_SYSROOT}/usr/share/pkgconfig")
