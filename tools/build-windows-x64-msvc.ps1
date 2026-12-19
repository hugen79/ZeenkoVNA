# Build ZeenkoVNA for Windows x64 with MSVC (Visual Studio 2022) instead of MinGW.
#
#   powershell -NoProfile -ExecutionPolicy Bypass -File tools\build-windows-x64-msvc.ps1
#   ... -QtRoot C:\Qt\6.10.3\msvc2022_64    pick the Qt kit explicitly
#   ... -Package                            also stage dist-msvc\ and zip it
#
# Requirements (checked below):
#   * Visual Studio 2022 Build Tools with the x64 C++ toolset (cl.exe under Hostx64\x64),
#   * Qt 6 for Windows x64 MSVC 2022: msvc2022_64 with the qtserialport module.
#
# Why: the MinGW package has to ship libstdc++/libgcc/libwinpthread and Qt's MinGW DLLs, which are
# noticeably larger than the MSVC ones; an MSVC build also matches the ARM64 package (same compiler
# family, same runtime), so both Windows packages are built the same way.
param(
    [string]$QtRoot = "",
    [string]$BuildDir = "build-windows-x64-msvc",
    [switch]$Package
)
$ErrorActionPreference = "Stop"
$projectRoot = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
$versionLine = Select-String -Path (Join-Path $projectRoot "CMakeLists.txt") -Pattern '^project\(ZeenkoVNA VERSION ([^ ]+)' | Select-Object -First 1
if (-not $versionLine) { Write-Host "cannot read the project version from CMakeLists.txt" -ForegroundColor Red; exit 1 }
$version = $versionLine.Matches[0].Groups[1].Value
$workspaceRoot = Split-Path $projectRoot -Parent

$cmake = Join-Path $workspaceRoot "tools\Tools\CMake_64\bin\cmake.exe"
if (-not (Test-Path $cmake)) {
    $cmd = Get-Command cmake -ErrorAction SilentlyContinue
    if ($cmd) { $cmake = $cmd.Source } else {
        Write-Host "cmake not found (looked in $workspaceRoot\tools\Tools\CMake_64 and PATH)" -ForegroundColor Red
        exit 1
    }
}

function Find-VsX64 {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} "Microsoft Visual Studio\Installer\vswhere.exe"
    if (-not (Test-Path $vswhere)) { return $null }
    $inst = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath 2>$null
    if (-not $inst) { return $null }
    $cl = Get-ChildItem (Join-Path $inst "VC\Tools\MSVC") -Directory -ErrorAction SilentlyContinue |
        Sort-Object Name -Descending |
        ForEach-Object { Join-Path $_.FullName "bin\Hostx64\x64\cl.exe" } |
        Where-Object { Test-Path $_ } |
        Select-Object -First 1
    if (-not $cl) { return $null }
    return @{ Install = $inst; Cl = $cl }
}

function Find-QtX64 {
    param([string]$Explicit)
    if ($Explicit) {
        if (Test-Path (Join-Path $Explicit "lib\cmake\Qt6SerialPort\Qt6SerialPortConfig.cmake")) { return $Explicit }
        return $null
    }
    foreach ($base in @("C:\Qt", (Join-Path $workspaceRoot "Qt"))) {
        if (-not (Test-Path $base)) { continue }
        $hit = Get-ChildItem $base -Directory -ErrorAction SilentlyContinue |
            ForEach-Object { Get-ChildItem $_.FullName -Directory -ErrorAction SilentlyContinue } |
            Where-Object { $_.Name -match '^msvc2022_64$' -and
                           (Test-Path (Join-Path $_.FullName "lib\cmake\Qt6SerialPort\Qt6SerialPortConfig.cmake")) } |
            Sort-Object FullName -Descending |
            Select-Object -First 1
        if ($hit) { return $hit.FullName }
    }
    return $null
}

$vs = Find-VsX64
$qt = Find-QtX64 -Explicit $QtRoot

$missing = @()
if (-not $vs) {
    $missing += "Visual Studio 2022 x64 C++ build tools (component 'MSVC v143 - VS 2022 C++ x64 build tools')"
}
if (-not $qt) {
    $missing += "Qt 6 for Windows x64 MSVC (e.g. C:\Qt\6.10.3\msvc2022_64 with the qtserialport module)"
}
if ($missing.Count -gt 0) {
    Write-Host "The MSVC x64 build is not available on this machine:" -ForegroundColor Yellow
    foreach ($m in $missing) { Write-Host "  - $m" }
    Write-Host ""
    Write-Host "Install them, then run this script again. Notes:" -ForegroundColor DarkGray
    Write-Host "  * Visual Studio Installer -> Modify -> Individual components -> 'MSVC v143 ... x64 build tools'."
    Write-Host "  * Qt Maintenance Tool -> Qt 6.10.x -> 'MSVC 2022 64-bit' plus the 'Qt Serial Port' module."
    exit 2
}

Write-Host "VS: $($vs.Install)"
Write-Host "Qt: $qt"

$build = Join-Path $projectRoot $BuildDir
& $cmake -S $projectRoot -B $build -G "Visual Studio 17 2022" -A x64 `
    -DCMAKE_PREFIX_PATH="$qt"
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

& $cmake --build $build --config Release --parallel
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

$exe = Join-Path $build "Release\ZeenkoVNA.exe"
if (-not (Test-Path $exe)) { $exe = Join-Path $build "ZeenkoVNA.exe" }
if (-not (Test-Path $exe)) {
    Write-Host "build finished but ZeenkoVNA.exe was not found under $build" -ForegroundColor Red
    exit 1
}
Write-Host "binary: $exe"

$testExe = Join-Path $build "Release\tst_core.exe"
if (-not (Test-Path $testExe)) {
    Write-Host "build finished but tst_core.exe was not found under $build" -ForegroundColor Red
    exit 1
}
# The test binary is linked against the shared Qt DLLs; unlike the MinGW build there is no copy
# of them next to the exe yet, so put the kit's bin directory on PATH for this run.
$env:PATH = (Join-Path $qt "bin") + ";" + $env:PATH
& $testExe | Select-Object -Last 2
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

if ($Package) {
    $stage = Join-Path $projectRoot "dist-msvc"
    if (Test-Path $stage) { Remove-Item $stage -Recurse -Force }
    New-Item -ItemType Directory -Force $stage | Out-Null
    Copy-Item $exe $stage
    # windeployqt runs natively here; keep the same pruning as the MinGW package (raster-only UI).
    $wd = Join-Path $qt "bin\windeployqt.exe"
    & $wd --release --no-translations --no-opengl-sw --no-system-d3d-compiler --no-system-dxc-compiler `
        --skip-plugin-types iconengines,networkinformation,tls,generic,imageformats `
        (Join-Path $stage "ZeenkoVNA.exe") | Out-Null
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    # The VC++ runtime is not part of Windows; take the x64 redist that belongs to the toolset.
    $crt = Get-ChildItem (Join-Path $vs.Install "VC\Redist\MSVC") -Directory -ErrorAction SilentlyContinue |
        ForEach-Object { Join-Path $_.FullName "x64\Microsoft.VC143.CRT" } |
        Where-Object { Test-Path $_ } | Select-Object -First 1
    if ($crt) {
        foreach ($dll in @("msvcp140.dll", "msvcp140_1.dll", "msvcp140_2.dll", "vcruntime140.dll",
                           "vcruntime140_1.dll", "concrt140.dll")) {
            $src = Join-Path $crt $dll
            if (Test-Path $src) { Copy-Item $src $stage }
        }
    }
    $zip = Join-Path $projectRoot "ZeenkoVNA-$version-win64.zip"
    if (Test-Path $zip) { Remove-Item $zip -Force }
    Compress-Archive -Path (Join-Path $stage "*") -DestinationPath $zip -Force
    Write-Host "package: $zip"
}
