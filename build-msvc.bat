@echo off
rem Windows x64 release built with MSVC (Visual Studio 2022) - the recommended package.
rem
rem   build-msvc.bat           configure + build + run the Release CTest suite
rem   build-msvc.bat dist      also stage dist-msvc\ and zip it as ZeenkoVNA-<version>-win64.zip
rem
rem Requires: VS 2022 build tools and the Qt 6 msvc2022_64 kit with the SerialPort module
rem (tools\build-windows-x64-msvc.ps1 checks both and explains what is missing).
setlocal
cd /d "%~dp0"
if /i "%1"=="dist" (
    powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0tools\build-windows-x64-msvc.ps1" -Package
) else (
    powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0tools\build-windows-x64-msvc.ps1"
)
exit /b %ERRORLEVEL%
