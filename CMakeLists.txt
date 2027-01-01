cmake_minimum_required(VERSION 3.21)
project(ZeenkoVNA VERSION 1.4.0 LANGUAGES CXX)

if(WIN32)
    enable_language(RC)   # windres compiles res/zeenkovna.rc (exe icon + version info)
endif()

if(NOT WIN32)
    # libusb-1.0 is the LibreVNA bulk transport (src/core/winusb.cpp) and the STM32 DFU firmware
    # updater (src/dfu/dfuusb_libusb.cpp) on Linux and macOS.
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(LIBUSB REQUIRED IMPORTED_TARGET libusb-1.0)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# auto-detect a Qt installed under C:/Qt if no prefix was given
if(NOT DEFINED CMAKE_PREFIX_PATH)
    file(GLOB _qt_candidates "C:/Qt/6.*/msvc*_64")
    if(_qt_candidates)
        list(SORT _qt_candidates)
        list(GET _qt_candidates -1 CMAKE_PREFIX_PATH)
        message(STATUS "Using Qt at ${CMAKE_PREFIX_PATH}")
    endif()
endif()

find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets SerialPort PrintSupport)
if(COMMAND qt_standard_project_setup)
    qt_standard_project_setup()
else()
    # Qt 6.2 (e.g. Ubuntu 22.04, the oldest supported LTS whose Qt we build the AppImage with)
    # has no qt_standard_project_setup(); enable the same defaults by hand.
    set(CMAKE_AUTOMOC ON)
    set(CMAKE_AUTOUIC ON)
    set(CMAKE_AUTORCC ON)
endif()

if(MSVC)
    add_compile_options(/utf-8 /W3)
    add_compile_definitions(NOMINMAX _USE_MATH_DEFINES)
endif()

# --- core: VNA protocol, device drivers, serial link. No QtWidgets. ---
qt_add_library(vna_core STATIC
    src/core/link.cpp
    src/core/nanovna.cpp
    src/core/litevna.cpp
    src/core/winusb.cpp
    src/core/librevna/protocol.cpp
    src/core/librevna/device.cpp
    src/core/librevna/firmware.cpp
    src/core/vna.cpp
    src/core/units.cpp
    src/core/formats.cpp
    src/core/imaging.cpp
    src/core/sweep.cpp
    src/core/log.cpp
    src/core/calibration.cpp
    src/core/calibration12.cpp
    src/core/export.cpp
    src/core/analysis.cpp
    src/core/accumulator.cpp
    src/core/sweepavere.cpp
    src/core/fft.cpp
    src/core/tdr.cpp
    src/core/timegate.cpp
    src/core/peaks.cpp
    src/core/deembedding.cpp
    src/core/tracepipeline.cpp
    src/core/referencefile.cpp
    src/core/settings.cpp
    src/core/calslot.cpp
    src/core/librecal.cpp
    src/core/ecalcapture.cpp
    src/core/deviceservice.cpp
    src/core/simulator.cpp
)
target_include_directories(vna_core PUBLIC src/core)
target_link_libraries(vna_core PUBLIC Qt6::Core Qt6::SerialPort)

if(WIN32)
    target_link_libraries(vna_core PUBLIC setupapi winusb)
else()
    target_link_libraries(vna_core PUBLIC PkgConfig::LIBUSB)
endif()

# --- DFU firmware upload: DfuSe protocol + Windows USB transports ---
add_library(vna_dfu STATIC
    src/dfu/dfufile.cpp
    src/dfu/dfuse.cpp
    src/dfu/dfuusb.cpp          # Windows: SetupAPI + WinUSB/libusb0/libusbK/STTub30 (empty elsewhere)
    src/dfu/dfuusb_libusb.cpp   # Linux/BSD: libusb-1.0 (empty on Windows)
    src/dfu/firmwareupdater.cpp
)
target_include_directories(vna_dfu PUBLIC src/dfu)
set_target_properties(vna_dfu PROPERTIES AUTOMOC ON)
target_link_libraries(vna_dfu PUBLIC Qt6::Core)
if(WIN32)
    # SetupAPI + WinUSB for the DFU bootloader transports.
    target_link_libraries(vna_dfu PUBLIC setupapi winusb)
else()
    # libusb-1.0 drives the STM32 DFU bootloader through usbfs (see src/dfu/dfuusb_libusb.cpp).
    target_link_libraries(vna_dfu PUBLIC PkgConfig::LIBUSB)
endif()

# --- QCustomPlot 2.1.1 (GPL), vendored unmodified ---
qt_add_library(qcustomplot STATIC vendor/qcustomplot/qcustomplot.cpp)
target_include_directories(qcustomplot PUBLIC vendor/qcustomplot)
target_link_libraries(qcustomplot PUBLIC Qt6::Widgets Qt6::PrintSupport)
if(MSVC)
    target_compile_options(qcustomplot PRIVATE /wd4996)
endif()

# --- the application UI (also linked by the offscreen regression tests) ---
qt_add_library(vna_ui STATIC
    src/ui/mainwindow.cpp
    src/ui/measurement.cpp
    src/ui/mathpipeline.cpp
    src/ui/advancedtools.cpp
    src/ui/gateeditor.cpp
    src/ui/tdrpeaks.cpp
    src/ui/smithchart.cpp
    src/ui/smithoverlay.cpp
    src/ui/chartpane.cpp
    src/ui/markerpixmap.cpp
    src/ui/ecaldialog.cpp
    src/ui/collapsiblesection.cpp
    src/ui/firmwaredialog.cpp
    src/ui/serialflashdialog.cpp
    src/ui/dialogchrome.cpp
    src/ui/i18n.cpp
    src/ui/theme.cpp
    src/ui/lang_zh.cpp
    src/ui/lang_es.cpp
    src/ui/lang_fr.cpp
    src/ui/lang_pt.cpp
    src/ui/lang_ru.cpp
    src/ui/lang_ja.cpp
    src/ui/lang_ko.cpp
    src/ui/lang_de.cpp
    src/ui/lang_uk.cpp
    src/ui/lang_pl.cpp
    src/ui/lang_nl.cpp
    src/ui/panelhost.cpp
    src/ui/buildinfo.cpp
)
target_include_directories(vna_ui PUBLIC src src/ui ${CMAKE_BINARY_DIR})
target_link_libraries(vna_ui PUBLIC vna_core vna_dfu qcustomplot Qt6::Widgets)
target_compile_definitions(vna_ui PRIVATE APP_VERSION="${PROJECT_VERSION}")

# --- the application ---
qt_add_executable(ZeenkoVNA WIN32 src/main.cpp)
if(WIN32)
    target_sources(ZeenkoVNA PRIVATE res/zeenkovna.rc)
    set_source_files_properties(res/zeenkovna.rc PROPERTIES COMPILE_DEFINITIONS
        "APP_VERSION_MAJOR=${PROJECT_VERSION_MAJOR};APP_VERSION_MINOR=${PROJECT_VERSION_MINOR};APP_VERSION_PATCH=${PROJECT_VERSION_PATCH};APP_VERSION_TEXT=\"${PROJECT_VERSION}\"")
endif()
if(APPLE)
    # macOS application bundle: CMake generates the Info.plist from these properties.
    target_sources(ZeenkoVNA PRIVATE res/zeenkovna.icns)
    set_source_files_properties(res/zeenkovna.icns PROPERTIES MACOSX_PACKAGE_LOCATION "Resources")
    set_target_properties(ZeenkoVNA PROPERTIES
        MACOSX_BUNDLE TRUE
        MACOSX_BUNDLE_BUNDLE_NAME "ZeenkoVNA"
        MACOSX_BUNDLE_GUI_IDENTIFIER "tech.zeenko.ZeenkoVNA"
        MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}"
        MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}"
        MACOSX_BUNDLE_ICON_FILE "zeenkovna.icns"
    )
endif()
# Window / taskbar icon: every size is a plain PNG, so the built-in image handler is enough.
qt_add_resources(ZeenkoVNA "app_icons"
    PREFIX "/icons"
    BASE res
    FILES
        res/zeenkovna-16.png
        res/zeenkovna-24.png
        res/zeenkovna-32.png
        res/zeenkovna-48.png
        res/zeenkovna-64.png
        res/zeenkovna-128.png
        res/zeenkovna-256.png
)

target_include_directories(ZeenkoVNA PRIVATE src src/ui ${CMAKE_BINARY_DIR})
target_link_libraries(ZeenkoVNA PRIVATE vna_ui)

# The MinGW linker keeps the DWARF tables unless told otherwise; they are dead weight in a release
# package (about half of the executable). MSVC already omits them without /DEBUG.
if(MINGW)
    target_link_options(ZeenkoVNA PRIVATE -s)
endif()

# About box build stamp: regenerated before every build so it really names this build.
add_custom_target(vna_build_stamp
    COMMAND ${CMAKE_COMMAND} -DOUT=${CMAKE_BINARY_DIR}/build_stamp.h
            -P ${CMAKE_SOURCE_DIR}/tools/write_build_stamp.cmake
    BYPRODUCTS ${CMAKE_BINARY_DIR}/build_stamp.h
    COMMENT "Stamping build time")
add_dependencies(ZeenkoVNA vna_build_stamp)
add_dependencies(vna_ui vna_build_stamp)

target_compile_definitions(ZeenkoVNA PRIVATE APP_VERSION="${PROJECT_VERSION}")

# --- install rules (used by the Linux build / AppImage, harmless on Windows) ---
include(GNUInstallDirs)
install(TARGETS ZeenkoVNA
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
    BUNDLE DESTINATION .)
install(FILES packaging/linux/zeenkovna.desktop
        DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
foreach(size 16 24 32 48 64 128 256)
    install(FILES res/zeenkovna-${size}.png
            DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/${size}x${size}/apps
            RENAME zeenkovna.png)
endforeach()

# --- unit and optional hardware smoke tests ---
enable_testing()
qt_add_executable(tst_core test/tst_core.cpp)
target_link_libraries(tst_core PRIVATE vna_core vna_dfu)
# markerpixmap.h carries the marker-triangle geometry as inline code (no Qt GUI symbols), so the
# placement can be checked without a QGuiApplication.
target_include_directories(tst_core PRIVATE src/ui)
add_test(NAME tst_core COMMAND tst_core)

# Regression suites for the review fixes and the 1.3.0 advanced features. These exercise
# malformed data and numerical edge cases without requiring any connected instrument.
find_package(Qt6 REQUIRED COMPONENTS Test)
foreach(suite numerics devices tdr touchstone librevna_cancel timegate peaks deembedding referencefile)
    add_executable(tst_review_${suite} test/tst_review_${suite}.cpp)
    target_include_directories(tst_review_${suite} PRIVATE src)
    target_link_libraries(tst_review_${suite} PRIVATE vna_core vna_dfu Qt6::Test)
    add_test(NAME tst_review_${suite} COMMAND tst_review_${suite})
endforeach()
qt_add_executable(tst_review_tracemath test/tst_review_tracemath.cpp)
target_include_directories(tst_review_tracemath PRIVATE src)
target_link_libraries(tst_review_tracemath PRIVATE vna_core Qt6::Test)
add_test(NAME tst_review_tracemath COMMAND tst_review_tracemath)
add_executable(tst_review_profiles test/tst_review_profiles.cpp)
target_link_libraries(tst_review_profiles PRIVATE vna_ui)
add_test(NAME tst_review_profiles COMMAND tst_review_profiles)
set_tests_properties(tst_review_profiles PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QPA_PLATFORMTHEME=")
foreach(suite gateeditor tdrpeaks smith)
    add_executable(tst_review_${suite} test/tst_review_${suite}.cpp)
    target_link_libraries(tst_review_${suite} PRIVATE vna_ui Qt6::Test)
    add_test(NAME tst_review_${suite} COMMAND tst_review_${suite})
    set_tests_properties(tst_review_${suite} PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QPA_PLATFORMTHEME=")
endforeach()
# Hardware probes are built and run explicitly (Linux/macOS need the udev rules for the USB devices).
add_executable(tst_librevna_hw EXCLUDE_FROM_ALL test/librevna_hw_smoke.cpp)
target_link_libraries(tst_librevna_hw PRIVATE vna_core)
target_include_directories(tst_librevna_hw PRIVATE src)
add_executable(tst_librecal_hw EXCLUDE_FROM_ALL test/librecal_hw_smoke.cpp)
target_link_libraries(tst_librecal_hw PRIVATE vna_core)
target_include_directories(tst_librecal_hw PRIVATE src)
add_executable(tst_ecal_hw EXCLUDE_FROM_ALL test/ecal_hw_smoke.cpp)
target_link_libraries(tst_ecal_hw PRIVATE vna_core)
target_include_directories(tst_ecal_hw PRIVATE src)
