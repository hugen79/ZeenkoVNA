# Build the Windows x64 release target on Linux with the **MSVC ABI**: clang-cl + lld-link, the
# MSVC CRT / Windows SDK extracted by xwin, and the Qt 6.10.3 "msvc2022_64" kit.
#
#   cmake -S . -B build-msvc-abix64 -DCMAKE_TOOLCHAIN_FILE=tools/toolchain-msvc-abix64.cmake \
#         -DCMAKE_BUILD_TYPE=Release -DQT_HOST_PATH=/opt/Qt/6.10.3/mingw_64
#   cmake --build build-msvc-abix64 --parallel
#
# Setup (once per machine): tools/setup-msvc-cross.sh
#
# This produces an exe that links vcruntime140 / msvcp140 like the real MSVC build, so it is the
# ABI-compatible counterpart of build-msvc.bat (it is not byte-identical: clang instead of cl.exe).
#
# QT_HOST_PATH points at the *mingw* kit on purpose: Qt's moc/rcc/uic are ABI-neutral code
# generators of the same 6.10.3 version, and those are the copies that tools/setup-mingw-cross.sh
# wraps for wine (the msvc kit's tools would need their own wrappers).
#
# Override locations with environment variables:
#   XWIN_ROOT          CRT + Windows SDK (default /opt/xwin)
#   QT_MSVC_ROOT       Qt msvc2022_64 kit (default /opt/Qt/6.10.3/msvc2022_64)

set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR x86_64)

set(CMAKE_C_COMPILER   clang-cl)
set(CMAKE_CXX_COMPILER clang-cl)
set(CMAKE_LINKER       lld-link)
set(CMAKE_AR           llvm-lib)
set(CMAKE_RC_COMPILER  llvm-rc)
set(CMAKE_MT           llvm-mt)

if(DEFINED ENV{XWIN_ROOT})
    set(XWIN_ROOT "$ENV{XWIN_ROOT}")
else()
    set(XWIN_ROOT "/opt/xwin")
endif()
if(DEFINED ENV{QT_MSVC_ROOT})
    set(QT_TARGET_ROOT "$ENV{QT_MSVC_ROOT}")
else()
    set(QT_TARGET_ROOT "/opt/Qt/6.10.3/msvc2022_64")
endif()

set(_crt "${XWIN_ROOT}/crt")
set(_sdk "${XWIN_ROOT}/sdk")

set(_msvc_include
    "/imsvc${_crt}/include"
    "/imsvc${_sdk}/include/ucrt"
    "/imsvc${_sdk}/include/um"
    "/imsvc${_sdk}/include/shared")
set(_msvc_libpath
    "/libpath:${_crt}/lib/x86_64"
    "/libpath:${_sdk}/lib/um/x86_64"
    "/libpath:${_sdk}/lib/ucrt/x86_64")

string(JOIN " " _include_flags ${_msvc_include})
string(JOIN " " _lib_flags ${_msvc_libpath})

# llvm-rc does not understand the clang /imsvc flags: give it plain include paths for winver.h etc.
set(CMAKE_RC_FLAGS_INIT "/I ${_sdk}/include/um /I ${_sdk}/include/shared /I ${_sdk}/include/ucrt")

set(CMAKE_C_FLAGS_INIT   "${_include_flags}")
set(CMAKE_CXX_FLAGS_INIT "${_include_flags}")
set(CMAKE_EXE_LINKER_FLAGS_INIT    "${_lib_flags}")
set(CMAKE_SHARED_LINKER_FLAGS_INIT "${_lib_flags}")
set(CMAKE_MODULE_LINKER_FLAGS_INIT "${_lib_flags}")

set(CMAKE_PREFIX_PATH "${QT_TARGET_ROOT}")
set(CMAKE_FIND_ROOT_PATH "${QT_TARGET_ROOT}" "${XWIN_ROOT}")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE BOTH)
