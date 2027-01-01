# ZeenkoVNA

A native Qt 6 desktop application for vector network analysers:

- **nanoVNA-H / nanoVNA-H4** (USB serial, v1 text protocol)
- **LiteVNA** (USB CDC, binary protocol)
- **LibreVNA** (USB bulk — WinUSB on Windows, libusb-1.0 on Linux/macOS — two-port)
- **LibreCAL** electronic-calibration module (USB CDC, SCPI)

It is a from-scratch C++20 / Qt 6 application. The device protocols and the analysis follow
[DiSlord/NanoVNA-App](https://github.com/DiSlord/NanoVNA-App) and the
[WebVNA](https://github.com/vkopitsa/WebVNA) reference implementation; the 12-term calibration
solver uses parts of an MIT-licensed implementation.

![ZeenkoVNA main window](docs/images/main.png)

## Supported hardware

| Device | Link | Points | Frequency | What is specific to it |
|---|---|---|---|---|
| nanoVNA-H | USB serial (v1 text protocol) | 101 | 10 kHz – 1.5 GHz (2 GHz tolerated) | IF bandwidth from the firmware menu, power 0–3, `capture` screenshot, `time` RTC, device-side calibration via the masked `scan` command (fw ≥ 7.0.1), STM32 **DFU** firmware update |
| nanoVNA-H4 | USB serial (v1 text protocol) | 401 | 10 kHz – 1.5 GHz (2 GHz tolerated) | as above, 480 × 320 screen capture |
| LiteVNA | USB CDC (binary protocol) | 65535 | 10 kHz – 6.3 GHz | IF averaging, two-band power, channel mode, battery gauge, RTC register, `0xEE` screenshot, serial-bootloader firmware update, device-side calibration (`DATA_MODE 3`) |
| **LibreVNA** | **USB bulk (WinUSB on Windows, libusb-1.0 on Linux/macOS, protocol 14)** | **4501** | **10 MHz – 6 GHz** | **full two-port measurement: S11/S21/S12/S22; IF bandwidth (100 Hz – 50 kHz), output power, MCU temperature; 12-term SOLT calibration; standby-triggered sweeps; `.vnafw` firmware update** |
| **LibreCAL** | **USB CDC (SCPI)** | — | — | **electronic-calibration module: one-port (Open/Short/Load) and two-port (12-term) e-cal, reads its own coefficient sets (e.g. FACTORY)** |

Anything the connected instrument cannot do is hidden from the UI — the Device panel of a nanoVNA
shows no LibreVNA rows, a LibreVNA shows no battery gauge or screen capture, and the simulator
controls disappear as soon as real hardware is connected.

## Features

- **Auto-detection** of the connected device: nanoVNA-H/H4, LiteVNA, LibreVNA or LibreCAL; the
  Device panel lists every port/device it recognises.
- **Stimulus**: start/stop frequency, centre/span, points, continuous sweep; per-family defaults
  (nanoVNA 0.1–900 MHz, LiteVNA 10 MHz–6.3 GHz, LibreVNA 10 MHz–6 GHz) and full validation against
  the instrument's own limits. Custom **segmented sweeps** combine up to nine bands into one trace;
  unswept gaps are removed from the X axis, segment boundaries are drawn and labelled, and traces
  are broken at real gaps. Normal sweeps above a device's per-pass point limit are split and
  stitched automatically in linear, logarithmic and CW modes.
- **37 trace formats**: LOGMAG, SWR, PHASE, UNWRAPPED PHASE, DELAY, SMITH, POLAR, LINEAR,
  REAL/IMAG, resistance/reactance, |Z|, Q, series/parallel L & C, conductance/susceptance,
  return loss, mismatch loss, gain.
- **Charts**: rectangular charts with linear or logarithmic frequency axis and a WebVNA-style auto
  scale (1-2-5 scale/div, snapped bottom); Smith chart (impedance grid, optional admittance grid)
  for S11 **and** S22 on a two-port instrument. Up to 8 traces across 4 chart slots; every trace
  keeps its own Y scale (auto or scale/div + ref + ref position). Two- and three-chart layouts
  (left/right, top/bottom, four three-chart arrangements) are in **Display → Layout**; a slot holding
  both rectangular and circular traces becomes an overlay chart.
- **Eight right-hand tabs** (Stimulus, Calibrate, Display, Markers, Measure, De-embedding, Device, Files) that work
  like WebVNA's panels: opening one closes the others and highlights the active button.
- **Per-chart tools**: **PNG** (save the plot as an image), **▣/❐** (fill the chart area / restore the
  layout) and **⛶** (fullscreen; `Esc` returns). Rectangular panes add a trace picker, `−`/`+`
  (1-2-5 scale/div), `▲`/`▼` (move the trace) and **Auto**; the mouse wheel over the Y-axis labels
  (Shift+wheel moves the trace) and dragging in the Y-axis gutter work too.
- **Markers**: up to 8 markers shown as numbered triangles on the curve plus a readout table with one
  value column per open trace (S11/S21/S12/S22 in that trace's format, R ± jX on the Smith chart).
  Keyboard frequency entry (MHz or `k/M/G`), step by one sweep point, per-marker tracking
  (max/min/peak/valley), search trace, `→ Start / Stop / Center / Span / E-delay` operations, and
  Δ readouts relative to a reference marker. Markers can be picked, dragged, double-clicked and
  right-clicked on the rectangular **and** the Smith chart. A **Peak Table** lists local maxima
  above a threshold, and linked marker groups A–D move together in frequency.
- **Measure analyses**, recomputed after every sweep: best match (SWR / return loss / |Z|) with the
  SWR < 2 band, series/parallel resonances with resistance, L-network match solutions, filter
  (IL, -3/-6/-60 dB edges, centre, Q, shape factor), crystal (fs/fp/Rm/Lm/Cm/Cp/Q), cable
  (delay, length from a velocity factor, loss) and series/shunt LC resonators.
- **Limit test**: piecewise-linear upper/lower limit lines for one trace, drawn as dashed lines on
  the chart with a centred **PASS** / **FAIL · n** badge; one point is a flat line, several give a
  sloped mask, and the limit test is saved with the settings.
- **Log dock** (`View → Show log`, `Ctrl+L`) with app events and an optional **comms monitor** that
  hex-dumps every serial transfer; **auto-save** writes each sweep into a chosen folder; the
  calibration is **staged** (measure the standards, then **Done (apply)** or **Discard**).
- **Calibration**: one-port **SOL / SOLT** with an ideal or measured cal-kit; **12-term SOLT** for
  the two-port LibreVNA (optional isolation); **electronic calibration** with a LibreCAL module
  (one- and two-port, using the module's own OPEN/SHORT/LOAD/THROUGH coefficients); **port
  extension** (delay/loss, both ports); per-device-family **calibration slots** (save/recall JSON);
  and “Use device's own calibration” for instruments that calibrate internally (LiteVNA
  `DATA_MODE 3`, nanoVNA masked `scan`) — that mode never stacks the app's calibration on top.
- **Advanced de-embedding and time-domain processing**: **TDR time gate** (FFT round trip, band-pass/
  band-stop, Hann/Hamming/rectangular), **Two-Thru** fixture de-embedding from a calibrated 2xThru,
  **matching-network** embedding/de-embedding (series/shunt R, L, C), **reference-impedance**
  renormalization (50/75 Ω or custom), and **through normalization** for S21/S12. Touchstone
  files with a non-50 Ω reference are converted to the internal 50 Ω basis on import.
- **Device panel**: model, firmware, hardware, protocol, serial number, link counters; battery,
  screen capture, RTC, IF bandwidth / averaging, output power, channel mode, MCU temperature
  (LibreVNA); simulator DUT — every row only where the connected instrument really has it.
- **Firmware update**: STM32 **DFU** for nanoVNA-H/H4 (`.dfu` / `.hex` / `.bin`, with a
  “Restart device” button; on Windows it accepts WinUSB, libusb-win32, libusbK and STTub30 drivers),
  **serial bootloader** for a LiteVNA that booted into it, and **`.vnafw`**
  for the LibreVNA (FPGA + CPU image, CRC-checked, with a protocol-mismatch warning). A finished
  update restarts the device into the new firmware automatically; the DFU path writes in 2 KB
  blocks with one address command per segment.
- **Export / import**: Touchstone `.s1p` / `.s2p` in **RI, MA or DB** format (file-name prefix
  configurable) and CSV; import `.s1p`/`.s2p` as reference traces; full settings export/import and
  reset. All numbers are written in the C locale (dot decimal separator) regardless of the system
  locale.
- **UI language**: 11 languages (English and 中文 included), picked in the Files tab and saved with
  the settings.
- **Built-in simulator**: click **Simulator** in the Device panel and pick a synthetic DUT (antenna,
  filter, crystal, cable, RLC, or a calibration standard) to test sweeps, markers, calibration and
  exports. There is also a two-port **LibreVNA demo** that speaks the real bulk protocol with a
  simulated DUT, so 12-term calibration and the LibreCAL e-cal flow can be exercised without
  hardware. `--sim` connects the simulator and sweeps once immediately; `--sim --run` sweeps
  continuously.

## Download and install

Release assets are built for Windows x64, Linux x86_64 (tar.gz and AppImage) and macOS (see the Releases page):

| Platform | Asset | Notes |
|---|---|---|
| Windows x64 | `ZeenkoVNA-<version>-win64.7z` | Self-contained: Qt 6 DLLs, `platforms/qwindows.dll`, `styles/qmodernwindowsstyle.dll` and the Visual C++ runtime. Windows 11 extracts 7z natively; older Windows needs [7-Zip](https://www.7-zip.org/) |
| Linux x86_64 | `ZeenkoVNA-<version>-linux-x86_64.tar.gz` | Installs to `/usr` with the desktop entry and icons; needs the distribution's Qt 6, Qt Serial Port and libusb packages |
| Linux x86_64 (AppImage) | `ZeenkoVNA-<version>-x86_64.AppImage` | Single file, no installation: bundles Qt 6, libusb and the xcb/offscreen platform plugins; needs FUSE (use `--appimage-extract-and-run` where FUSE is unavailable) |
| macOS x86_64 | `ZeenkoVNA-<version>-macos.dmg` | App bundle; runs on Apple Silicon through Rosetta |

**Windows:** extract to a directory you can write to and run `ZeenkoVNA.exe`. The first start
creates the settings under `HKCU\Software\ZeenKo\ZeenkoVNA`. nanoVNA/LiteVNA install their USB
serial driver automatically. The LibreVNA's WinUSB driver normally ships with Windows itself;
install the driver from the LibreVNA software package only if the device appears as an unknown
device.

**Linux:** `sudo tar -xzf ZeenkoVNA-<version>-linux-x86_64.tar.gz -C /` and run `ZeenkoVNA`.
Or run the AppImage directly: `chmod +x ZeenkoVNA-<version>-x86_64.AppImage && ./ZeenkoVNA-<version>-x86_64.AppImage`
(it still needs the udev rule for serial/USB access).
For serial-port permissions without root, install the udev rule from `packaging/linux/` — see
[docs/LINUX.md](docs/LINUX.md) ([English](docs/LINUX-EN.md)) for the distribution package names and details.

**macOS:** open the DMG and drag `ZeenkoVNA` to Applications.

**User manuals:** [中文使用说明书 PDF](docs/USER-GUIDE-ZH.pdf) ·
[English user guide PDF](docs/USER-GUIDE-EN.pdf) · Markdown sources:
[中文](docs/USER-GUIDE-ZH.md), [English](docs/USER-GUIDE-EN.md).
The manuals cover installation, every panel, calibration, firmware updates, the simulator,
shortcuts, troubleshooting and the licence notices.

## Building

Requirements: Qt 6 with *Qt Serial Port*, CMake 3.21+, a C++20 compiler, and **libusb-1.0**
(with pkg-config) on Linux and macOS — it drives the LibreVNA bulk transport and the DFU
firmware updater.

### Windows x64 — MSVC (Visual Studio 2022)

```
build-msvc.bat            # configure + build + tst_core
build-msvc.bat dist       # also stage dist-msvc\ and zip it as ZeenkoVNA-<version>-win64.zip
```

`build-msvc.bat` calls [tools/build-windows-x64-msvc.ps1](tools/build-windows-x64-msvc.ps1),
which checks for the VS 2022 x64 toolset and the Qt `msvc2022_64` kit (with the SerialPort module)
and prints what to install when either is missing.

### Windows x64 — size-optimized cross build (Linux host)

The official Windows GitHub release asset is built by the Release workflow on `windows-2022` with
MSVC (`build-msvc.bat dist`). The optional size-optimized cross build described below runs on a
Linux host with **clang-cl + lld**, the MSVC CRT/Windows SDK fetched by
[xwin](https://github.com/Jake-Shadle/xwin), and the Qt `msvc2022_64` kit. It produces the same MSVC
ABI as `build-msvc.bat` and adds size flags (`-Os /Ob1` + thin LTO):

```
./tools/setup-mingw-cross.sh            # once: MinGW, wine, Qt mingw_64 (moc/rcc/uic for wine)
./tools/setup-msvc-cross.sh             # once: clang/lld, xwin CRT/SDK, Qt msvc2022_64
./tools/build-win64-size.sh --package
# -> build-msvc-abix64-size/ZeenkoVNA.exe and ZeenkoVNA-<version>-win64.7z
```

The package step copies the Visual C++ runtime DLLs (`concrt140.dll`, `msvcp140*.dll`,
`vcruntime140*.dll`, `icuuc.dll`) from `VCRT_DIR` (default `/opt/msvc-runtime`); they are not part of
this repository. Set `VCRT_DIR` to a folder that has them.

See [tools/setup-msvc-cross.sh](tools/setup-msvc-cross.sh) and
[tools/setup-mingw-cross.sh](tools/setup-mingw-cross.sh) for what each step installs.

### Windows x64 — MinGW (fallback without Visual Studio)

```
cmake -S . -B build -G "MinGW Makefiles" -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_PREFIX_PATH=<Qt>/6.10.3/mingw_64
cmake --build build --parallel
ctest --test-dir build --output-on-failure   # runs tst_core
```

`build.bat` wraps the MinGW build (add `dist` to also stage `dist\` and zip it as
`ZeenkoVNA-<version>-win64-mingw.zip`).

### Linux

```bash
sudo apt install build-essential cmake pkg-config qt6-base-dev libqt6serialport6-dev \
    libgl1-mesa-dev libusb-1.0-0-dev fonts-noto-cjk
./build-linux.sh        # configure + build + ctest
```

Copy the udev rules so the VNA / LibreCAL serial ports are accessible without root:

```bash
sudo cp packaging/linux/99-zeenkovna.rules /etc/udev/rules.d/
sudo udevadm control --reload-rules && sudo udevadm trigger --subsystem-match=tty --subsystem-match=usb
```

On Linux and macOS the LibreVNA is opened through **libusb-1.0** (the same protocol code as the
Windows WinUSB path) — no kernel driver is needed, just the rules above. The AppImage bundles
libusb and Qt, so it needs only the udev rule:

```bash
./tools/make-appimage.sh    # after ./build-linux.sh; downloads linuxdeploy and the runtime on first use
```

The rule covers the nanoVNA, LiteVNA, **LibreVNA** (bulk USB) and LibreCAL ids. Step-by-step guide
(dependencies per distribution, permissions, udev rules, verification, troubleshooting, WSL2):
**[docs/LINUX.md](docs/LINUX.md)** ([English](docs/LINUX-EN.md)).

### macOS

```bash
brew install libusb pkg-config
python3 -m pip install aqtinstall
python3 -m aqt install-qt mac desktop 6.10.3 clang_64 -O ~/Qt --archives qtbase
python3 -m aqt install-qt mac desktop 6.10.3 clang_64 -O ~/Qt -m qtserialport
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH="$HOME/Qt/6.10.3/macos"
cmake --build build --parallel
./build/tst_core
~/Qt/6.10.3/macos/bin/macdeployqt build/ZeenkoVNA.app -dmg
```

The build produces `build/ZeenkoVNA.app` (and `ZeenkoVNA.dmg` after `macdeployqt`). The app bundle
is declared in `CMakeLists.txt` (`MACOSX_BUNDLE_*` properties) and uses `res/zeenkovna.icns`.

### ARM Linux (Raspberry Pi and other SBCs)

The ARM versions are cross-built from an x86_64 Debian/Ubuntu host (WSL works) against the
distribution's own Qt 6 packages:

```bash
sudo tools/build-linux-arm.sh arm64            # aarch64: Pi OS 64-bit, Ubuntu/Debian arm64
sudo tools/build-linux-arm.sh armhf --package  # 32-bit: Pi OS armhf
```

Output: `build-linux-<arch>/ZeenkoVNA` and, with `--package`,
`dist-linux/ZeenkoVNA-linux-<arch>.tar.gz` (`usr/bin` + `.desktop` + icons).

### Windows on ARM (arm64)

`tools/build-windows-arm64.ps1` builds the native ARM64 Windows version. It needs Visual Studio 2022
with the ARM64 C++ build tools and Qt 6 for Windows ARM64
(`win64_msvc2022_arm64_cross_compiled`); an x64 kit of the same version supplies `QT_HOST_PATH`.

```powershell
python -m aqt install-qt windows desktop 6.10.3 win64_msvc2022_arm64_cross_compiled -O C:\Qt -m qtserialport
python -m aqt install-qt windows desktop 6.10.3 win64_msvc2022_64 -O C:\Qt --archives qtbase   # host tools
powershell -NoProfile -ExecutionPolicy Bypass -File tools\build-windows-arm64.ps1 -Package
```

### Tests

`tst_core` (350+ assertions) covers the calibration maths, the device protocols, the DfuSe state
machine against a mock bootloader, the simulator, settings migration and the UI helpers that do not
need a window. Hardware smoke tests are built on demand:

```
cmake --build build-windows-x64-msvc --config Release --target tst_librevna_hw   # sweeps + standby
cmake --build build-windows-x64-msvc --config Release --target tst_ecal_hw       # LibreCAL 12-term
```

## Quick start

1. Plug in the VNA, pick its port (or its USB serial for a LibreVNA) and click **Connect**.
2. Set start/stop frequency and points, choose a **Format**, click **Sweep** (or **Run** for a
   continuous sweep).
3. To calibrate: connect Open → **Open**, Short → **Short**, Load → **Load** (and Thru → **Thru** for
   S21; on a LibreVNA the Port 1/Port 2 SOL groups and the THROUGH give the full 12-term set), then
   **Done (apply)**.
4. **Save S1P / S2P / CSV** exports the (calibrated) trace.

Each chart pane has its own tool strip in its header; the chart type of each of the four slots is
chosen in the Display panel. Hovering a rectangular chart shows a crosshair readout, double-click
places the active marker, dragging moves it, and the right-click menu adds or deletes markers. The
same gestures work on the Smith chart's markers.

To try it without hardware, click **Simulator** in the Device panel, pick a DUT, then **Sweep**, or
start the app with `ZeenkoVNA.exe --sim` / `--sim --run`. The data is synthetic and uncalibrated, so
the SOLT and 12-term calibration flows can be exercised end to end.

## License and notices

This software is released under **GPL-3.0-or-later** (see [LICENSE](LICENSE)). It uses **Qt 6**
(LGPL-3) and **QCustomPlot 2.1.1** (GPL), vendored unmodified in `vendor/qcustomplot`. Device
protocols and algorithms are ported from DiSlord/NanoVNA-App and WebVNA; parts of the 12-term
calibration solver come from an MIT-licensed implementation.

Zeenko reserves all rights to the trademarks and patents mentioned in this software.
Zeenko 对上述软件中提及的商标和专利保留专用权。

Zeenko, LiteVNA, LibreVNA and LibreCAL are trademarks of Zeenko. nanoVNA-H and nanoVNA-H4 are
vector network analysers developed by Zeenko. Other product names are the trademarks or product
names of their respective owners and are used only to describe compatibility.
Zeenko、LiteVNA、LibreVNA、LibreCAL 是 Zeenko 的商标；nanoVNA-H 与 nanoVNA-H4 是 Zeenko 开发的矢量网络分析仪；
其它产品名称属其各自所有者，仅用于说明兼容性。
