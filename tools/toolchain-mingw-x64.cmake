# Cross-compile the Windows x64 build on Linux with MinGW-w64 + the Qt 6.10.3 "mingw_64" kit.
#
#   cmake -S . -B build-mingw-x64 -DCMAKE_TOOLCHAIN_FILE=tools/toolchain-mingw-x64.cmake \
#         -DCMAKE_BUILD_TYPE=Release -DQT_HOST_PATH=/opt/Qt/6.10.3/mingw_64
#   cmake --build build-mingw-x64 --parallel
#
# Setup (once per machine): tools/setup-mingw-cross.sh
#
# Notes
#  * MinGW ABI is not the MSVC ABI. The exe links libstdc++-6 / libgcc_s_seh-1 / libwinpthread-1
#    and the Qt mingw_64 DLLs, not the msvc2022_64 runtime. For the official release build use
#    build-msvc.bat on Windows.
#  * QT_HOST_PATH is the same mingw kit: Qt's build tools (moc/rcc/uic) are Windows exes and run
#    through wine. setup-mingw-cross.sh installs wine, registers binfmt for PE, and puts small
#    wrapper scripts in front of bin/{moc,rcc,uic}.exe (Qt's -h/--version output hangs under wine,
#    so the wrappers answer those flags themselves).
#
# Override the Qt locations with environment variables when they live somewhere else:
#   QT_MINGW_ROOT   target kit   (default /opt/Qt/6.10.3/mingw_64)

set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR x86_64)

set(CMAKE_C_COMPILER   x86_64-w64-mingw32-gcc)
set(CMAKE_CXX_COMPILER x86_64-w64-mingw32-g++)
set(CMAKE_RC_COMPILER  x86_64-w64-mingw32-windres)
set(CMAKE_AR           x86_64-w64-mingw32-ar)
set(CMAKE_RANLIB       x86_64-w64-mingw32-ranlib)
set(CMAKE_STRIP        x86_64-w64-mingw32-strip)

if(DEFINED ENV{QT_MINGW_ROOT})
    set(QT_TARGET_ROOT "$ENV{QT_MINGW_ROOT}")
else()
    set(QT_TARGET_ROOT "/opt/Qt/6.10.3/mingw_64")
endif()

if(NOT QT_HOST_PATH)
    set(QT_HOST_PATH "${QT_TARGET_ROOT}" CACHE PATH "Host Qt used for moc/rcc/uic (wine wrappers)")
endif()

set(CMAKE_PREFIX_PATH "${QT_TARGET_ROOT}")
set(CMAKE_FIND_ROOT_PATH "${QT_TARGET_ROOT}" /usr/x86_64-w64-mingw32)
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE BOTH)
