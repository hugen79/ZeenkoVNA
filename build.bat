@echo off
rem Configure + build + unit-test with the workspace MinGW-w64 GCC 13 toolchain.
rem This is the fallback build; the MSVC package (build-msvc.bat) is smaller and is what release
rem builds use.
rem
rem   build.bat        configure (MinGW Makefiles), build, run CTest
rem   build.bat dist   additionally stage dist\ and zip it as ZeenkoVNA-<version>-win64-mingw.zip
setlocal
cd /d "%~dp0"

rem Toolchain, all under the workspace (the parent of this project directory):
for %%I in ("%~dp0..") do set "ROOT=%%~fI"
set "MINGW=%ROOT%\tools\Tools\mingw1310_64"
set "CMAKEDIR=%ROOT%\tools\Tools\CMake_64"
set "QTDIR=%ROOT%\Qt\6.10.3\mingw_64"
set "PATH=%MINGW%\bin;%CMAKEDIR%\bin;%PATH%"

cmake -S . -B build -G "MinGW Makefiles" -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH="%QTDIR%"
if errorlevel 1 exit /b 1
cmake --build build --parallel
if errorlevel 1 exit /b 1

rem Runtime DLLs and platform plugins for the app and the offscreen regression tests.
for %%d in (Qt6Core Qt6Gui Qt6Widgets Qt6SerialPort Qt6PrintSupport Qt6Test) do copy /y "%QTDIR%\bin\%%d.dll" build\ >nul || exit /b 1
for %%d in (libgcc_s_seh-1 libstdc++-6 libwinpthread-1) do copy /y "%MINGW%\bin\%%d.dll" build\ >nul
if not exist build\platforms mkdir build\platforms
for %%p in (qwindows qoffscreen) do copy /y "%QTDIR%\plugins\platforms\%%p.dll" build\platforms\ >nul || exit /b 1

ctest --test-dir build --output-on-failure --no-tests=error
if errorlevel 1 exit /b 1

if /i not "%1"=="dist" exit /b 0

if exist dist rmdir /s /q dist
mkdir dist
copy /y build\ZeenkoVNA.exe dist\ >nul
rem Pruned deployment: the UI is raster-painted (QCustomPlot + QWidgets, no QOpenGLWidget), so the
rem software OpenGL fallback (opengl32sw.dll, ~20 MB) and the D3D/DXC shader compiler DLLs are never
rem loaded. The icon/network/tls/generic/imageformat plugins cover formats this app never opens
rem (its icons and chart exports use the built-in PNG handler), so they only pull in Qt6Svg and
rem Qt6Network. Skipping both keeps the package at roughly half the size.
"%QTDIR%\bin\windeployqt.exe" --release --no-translations --no-opengl-sw --no-system-d3d-compiler --no-system-dxc-compiler --skip-plugin-types iconengines,networkinformation,tls,generic,imageformats dist\ZeenkoVNA.exe >nul
if errorlevel 1 exit /b 1

rem Keep in sync with project(VERSION) in CMakeLists.txt; default only if the line is missing.
set "APPVER=1.4.0"
for /f "tokens=3" %%v in ('findstr /b /c:"project(ZeenkoVNA VERSION" CMakeLists.txt') do set "APPVER=%%v"
powershell -NoProfile -Command "$ErrorActionPreference = 'Stop'; Compress-Archive -Path dist\* -DestinationPath ZeenkoVNA-%APPVER%-win64-mingw.zip -Force"
if errorlevel 1 exit /b 1
echo ZeenkoVNA-%APPVER%-win64-mingw.zip
