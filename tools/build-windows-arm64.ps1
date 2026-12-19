# Build ZeenkoVNA for Windows on ARM (arm64) from an x64 host.
#
#   powershell -NoProfile -ExecutionPolicy Bypass -File tools\build-windows-arm64.ps1
#   ... -QtRoot C:\Qt\6.10.3\msvc2022_arm64    pick the Qt kit explicitly
#   ... -Package                               also stage dist-win-arm64\ and zip it
#
# Requirements (the script checks them and says what is missing):
#   * Visual Studio 2022 with the "Desktop development with C++" workload and the
#     "MSVC v143 - VS 2022 C++ ARM64/ARM64EC build tools" component (x64-hosted arm64 compiler),
#   * Qt 6 for Windows ARM64 (maintenance tool / online installer: MSVC 2022 arm64, 6.10.x).
#     Qt ships no MinGW or LLVM-MinGW kit for Windows on ARM, so this target needs the MSVC kit.
#
# The result is a native ARM64 executable plus the Qt runtime DLLs (taken from the arm64 kit, since
# windeployqt from that kit is itself an ARM64 program and cannot run on the x64 build host).
param(
    [string]$QtRoot = "",
    [string]$BuildDir = "build-windows-arm64",
    [switch]$Package
)
$ErrorActionPreference = "Stop"
$projectRoot = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
$versionLine = Select-String -Path (Join-Path $projectRoot "CMakeLists.txt") -Pattern '^project\(ZeenkoVNA VERSION ([^ ]+)' | Select-Object -First 1
if (-not $versionLine) { Write-Host "cannot read the project version from CMakeLists.txt" -ForegroundColor Red; exit 1 }
$version = $versionLine.Matches[0].Groups[1].Value
$workspaceRoot = Split-Path $projectRoot -Parent

# cmake may not be on PATH (the Windows build normally gets it from build.bat); find the workspace
# copy first, then fall back to PATH.
$cmake = Join-Path $workspaceRoot "tools\Tools\CMake_64\bin\cmake.exe"
if (-not (Test-Path $cmake)) {
    $cmd = Get-Command cmake -ErrorAction SilentlyContinue
    if ($cmd) { $cmake = $cmd.Source } else {
        Write-Host "cmake not found (looked in $workspaceRoot\tools\Tools\CMake_64 and PATH)" -ForegroundColor Red
        exit 1
    }
}

function Find-VsArm64 {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} "Microsoft Visual Studio\Installer\vswhere.exe"
    if (-not (Test-Path $vswhere)) { return $null }
    $inst = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.ARM64 -property installationPath 2>$null
    if (-not $inst) { return $null }
    $cl = Get-ChildItem (Join-Path $inst "VC\Tools\MSVC") -Directory -ErrorAction SilentlyContinue |
        Sort-Object Name -Descending |
        ForEach-Object { Join-Path $_.FullName "bin\Hostx64\arm64\cl.exe" } |
        Where-Object { Test-Path $_ } |
        Select-Object -First 1
    if (-not $cl) { return $null }
    return @{ Install = $inst; Cl = $cl }
}

function Find-QtArm64 {
    param([string]$Explicit)
    if ($Explicit) {
        if (Test-Path (Join-Path $Explicit "lib\cmake\Qt6\Qt6Config.cmake")) { return $Explicit }
        return $null
    }
    foreach ($base in @("C:\Qt", (Join-Path $workspaceRoot "Qt"))) {
        if (-not (Test-Path $base)) { continue }
        $hit = Get-ChildItem $base -Directory -ErrorAction SilentlyContinue |
            ForEach-Object { Get-ChildItem $_.FullName -Directory -ErrorAction SilentlyContinue } |
            Where-Object { $_.Name -match '^msvc.*arm64$' -and (Test-Path (Join-Path $_.FullName "lib\cmake\Qt6\Qt6Config.cmake")) } |
            Sort-Object FullName -Descending |
            Select-Object -First 1
        if ($hit) { return $hit.FullName }
    }
    return $null
}

$vs = Find-VsArm64
$qt = Find-QtArm64 -Explicit $QtRoot

# The official Windows ARM64 Qt kit is a cross-compiled build: its moc/rcc are ARM64 programs, which
# cannot run on this x64 host. Qt's CMake configs therefore need QT_HOST_PATH pointing at an x64 kit
# of the same Qt version (the sibling msvc2022_64 directory of the same Qt release).
$qtHost = $null
if ($qt) {
    $sibling = Join-Path (Split-Path $qt -Parent) "msvc2022_64"
    if (Test-Path (Join-Path $sibling "bin\moc.exe")) { $qtHost = $sibling }
    if (-not $qtHost) {
        $qtHost = Get-ChildItem (Split-Path $qt -Parent) -Directory -ErrorAction SilentlyContinue |
            Where-Object { (Test-Path (Join-Path $_.FullName "bin\moc.exe")) -and ($_.FullName -ne $qt) } |
            Select-Object -First 1 -ExpandProperty FullName
    }
}

$missing = @()
if (-not $vs) {
    $missing += "Visual Studio 2022 ARM64 C++ build tools (component 'MSVC v143 - VS 2022 C++ ARM64 build tools')"
}
if (-not $qt) {
    $missing += "Qt 6 for Windows ARM64 (e.g. C:\Qt\6.10.3\msvc2022_arm64) - pass -QtRoot <path>"
}
if ($qt -and -not $qtHost) {
    $missing += ("an x64 Qt 6 kit of the same version for QT_HOST_PATH (moc/rcc), e.g. " +
                 "C:\Qt\<version>\msvc2022_64 (qtbase archive is enough)")
}
if ($missing.Count -gt 0) {
    Write-Host "Windows ARM64 is not available on this machine:" -ForegroundColor Yellow
    foreach ($m in $missing) { Write-Host "  - $m" }
    Write-Host ""
    Write-Host "Install them, then run this script again. Notes:" -ForegroundColor DarkGray
    Write-Host "  * Visual Studio Installer -> Modify -> Individual components -> search 'ARM64'."
    Write-Host "  * Qt Maintenance Tool -> Add/Remove -> Qt 6.10.x -> 'MSVC 2022 ARM64'."
    Write-Host "  * Qt has no MinGW/LLVM-MinGW kit for Windows on ARM; the MSVC kit is the supported one."
    Write-Host "  * The ARM64 kit is cross-compiled, so an x64 kit of the same version is needed as host tools."
    exit 2
}

Write-Host "VS:   $($vs.Install)"
Write-Host "Qt:   $qt"
Write-Host "Host: $qtHost"

$build = Join-Path $projectRoot $BuildDir
& $cmake -S $projectRoot -B $build -G "Visual Studio 17 2022" -A ARM64 `
    -DCMAKE_PREFIX_PATH="$qt" -DQT_HOST_PATH="$qtHost"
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

if ($Package) {
    $stage = Join-Path $projectRoot "dist-win-arm64"
    if (Test-Path $stage) { Remove-Item $stage -Recurse -Force }
    New-Item -ItemType Directory -Force $stage | Out-Null
    Copy-Item $exe $stage
    # Runtime DLLs come from the arm64 kit (its windeployqt cannot run on this x64 host).
    foreach ($dll in @("Qt6Core", "Qt6Gui", "Qt6Widgets", "Qt6SerialPort", "Qt6PrintSupport", "Qt6Network")) {
        $src = Join-Path $qt "bin\$dll.dll"
        if (Test-Path $src) { Copy-Item $src $stage }
    }
    foreach ($p in @("platforms", "styles", "imageformats", "iconengines", "tls", "networkinformation")) {
        $src = Join-Path $qt "plugins\$p"
        if (Test-Path $src) {
            New-Item -ItemType Directory -Force (Join-Path $stage $p) | Out-Null
            # Only the release plugins: the kit also ships *d.dll debug builds that need the debug
            # Qt DLLs, which a release package does not carry.
            Get-ChildItem $src -File | Where-Object { $_.Name -notmatch 'd\.dll$' } |
                ForEach-Object { Copy-Item $_.FullName (Join-Path $stage $p) }
        }
    }
    # Optional software OpenGL fallback / shader compiler, when the kit ships them.
    foreach ($extra in @("opengl32sw.dll", "d3dcompiler_47.dll")) {
        $src = Join-Path $qt "bin\$extra"
        if (Test-Path $src) { Copy-Item $src $stage }
    }
    # The VC++ runtime is not part of Windows; take the ARM64 redist that belongs to the toolset.
    $crt = Get-ChildItem (Join-Path $vs.Install "VC\Redist\MSVC") -Directory -ErrorAction SilentlyContinue |
        ForEach-Object { Join-Path $_.FullName "arm64\Microsoft.VC143.CRT" } |
        Where-Object { Test-Path $_ } | Select-Object -First 1
    if ($crt) {
        foreach ($dll in @("msvcp140.dll", "msvcp140_1.dll", "msvcp140_2.dll", "vcruntime140.dll",
                           "vcruntime140_1.dll", "concrt140.dll")) {
            $src = Join-Path $crt $dll
            if (Test-Path $src) { Copy-Item $src $stage }
        }
    }
    $zip = Join-Path $projectRoot "ZeenkoVNA-$version-win-arm64.zip"
    if (Test-Path $zip) { Remove-Item $zip -Force }
    Compress-Archive -Path (Join-Path $stage "*") -DestinationPath $zip -Force
    Write-Host "package: $zip"
}
