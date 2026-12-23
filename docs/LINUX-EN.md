# Building, running and connecting devices on Linux

This guide covers: installing dependencies → building → running → **serial-port permissions and
udev rules (LiteVNA / nanoVNA / LibreVNA / LibreCAL)** → verifying the connection → troubleshooting.

> 中文版本：[LINUX.md](LINUX.md)

Tested on: Ubuntu 24.04 (x86_64), GCC 13.3, Qt 6.4.2, CMake 3.28 — `ctest` passes and the UI was
verified under WSLg.

> Project structure and modules: [README.md](../README.md); user guide:
> [USER-GUIDE-EN.md](USER-GUIDE-EN.md).

---

## 1. Support status

| Feature | Linux | Notes |
|---|---|---|
| Build | ✅ | one command: `build-linux.sh` |
| Serial devices (sweep / calibration / port extension / TDR …) | ✅ | through `Qt6::SerialPort`; the device is `/dev/ttyACM*` |
| LiteVNA / nanoVNA-H / nanoVNA-H4 | ✅ | see section 5 for permissions and rules |
| LibreVNA (two-port, USB bulk) | ✅ | through **libusb-1.0** (the non-Windows branch of `src/core/winusb.cpp`; Windows uses WinUSB); needs the `libusb-1.0-0-dev` build dependency and the `1209:4121` udev rule (section 5) |
| LibreCAL electronic calibration | ✅ | it is also a **CDC serial port** (SCPI), not libusb |
| Firmware update (DFU) | ✅ | through libusb-1.0 (needs `libusb-1.0-0-dev` and the DFU udev rule) |
| Icons / desktop entry | ✅ | `cmake --install` installs the `.desktop` file and hicolor icons |

---

## 2. Installing dependencies

**Debian / Ubuntu 22.04+**

```bash
sudo apt update
sudo apt install -y build-essential cmake pkg-config \
    qt6-base-dev libqt6serialport6-dev libgl1-mesa-dev qt6-base-dev-tools \
    libusb-1.0-0-dev fonts-noto-cjk
```

If your distribution names the Serial Port development package `qt6-serialport-dev` (Debian 13 and
newer), install that instead of `libqt6serialport6-dev`.

**Fedora**

```bash
sudo dnf install -y gcc-c++ cmake pkgconf-pkg-config qt6-qtbase-devel qt6-qtserialport-devel \
    mesa-libGL-devel libusbx-devel google-noto-sans-cjk-fonts
```

**Arch**

```bash
sudo pacman -S --needed base-devel cmake pkgconf qt6-base qt6-serialport libusb noto-fonts-cjk
```

Optional:

| Package | Purpose |
|---|---|
| `qt6-wayland` | native Wayland; the app also runs without it (Qt falls back to X11), and the startup message `Could not find the Qt platform plugin "wayland"` is harmless |
| `libqt6opengl6` etc. | usually pulled in by `qt6-base-dev` |

> Qt needs to be **6.2 or newer** (tested with 6.4.2 on Linux; the Windows build uses 6.10.3). The
> C++ compiler must support **C++20**.

---

## 3. Building

```bash
cd ZeenkoVNA

./build-linux.sh                # configure + build + ctest
./build-linux.sh --no-tests     # build only
./build-linux.sh --install DESTDIR=/tmp/appdir   # staged install (AppImage-style layout)
./build-linux.sh --package      # also write ZeenkoVNA-<version>-linux-x86_64.tar.gz
```

Equivalent manual steps:

```bash
cmake -S . -B build-linux -DCMAKE_BUILD_TYPE=Release
cmake --build build-linux --parallel "$(nproc)"
ctest --test-dir build-linux --output-on-failure
```

Output: `build-linux/ZeenkoVNA` (ELF64 x86-64).

### 3b. ARM (Raspberry Pi and other SBCs) cross build

Cross-build on an x86_64 Debian/Ubuntu host (tested in WSL2 Ubuntu 24.04) against the distribution's
own Qt 6 packages — no Qt build is needed:

```bash
sudo tools/build-linux-arm.sh arm64              # aarch64: Pi OS 64-bit, Ubuntu/Debian arm64
sudo tools/build-linux-arm.sh armhf --package    # 32-bit: Pi OS armhf
```

What the script does:

1. installs `g++-aarch64-linux-gnu` / `g++-arm-linux-gnueabihf`, `pkg-config` and the host Qt tools
   (moc/rcc from `qt6-base-dev-tools`);
2. pins `/etc/apt/sources.list.d/ubuntu.sources` to amd64 and adds `ports.ubuntu.com` (ARM packages
   live in ports, not in the main mirror), `dpkg --add-architecture arm64/armhf`;
3. downloads the target-architecture `qt6-base-dev`, `libqt6serialport6-dev` and `libusb-1.0-0-dev`
   with `apt-get install --download-only` and unpacks only the **target-architecture** .debs into
   `/opt/zeenkovna-sysroot-<arch>` (the host packages stay untouched);
4. configures with `tools/linux-arm-toolchain.cmake` (`ZEENKO_TRIPLE` / `ZEENKO_SYSROOT` environment
   variables, `QT_HOST_PATH=/opt/zeenkovna-host-qt` pointing at a symlink prefix for the host
   moc/rcc);
5. builds `build-linux-<arch>/ZeenkoVNA`; with `--package` it also packs
   `dist-linux/ZeenkoVNA-linux-<arch>.tar.gz` (`usr/bin` + `.desktop` + icons, installable with
   `tar -xzf … -C /`).

Verify the output:

```bash
file build-linux-arm64/ZeenkoVNA   # ELF 64-bit LSB pie executable, ARM aarch64 …
file build-linux-armhf/ZeenkoVNA   # ELF 32-bit LSB pie executable, ARM, EABI5 …
```

The target still needs the system Qt 6 runtime libraries (`libqt6widgets6 libqt6serialport6
libqt6printsupport6` etc. — like the x86_64 package, it is dynamically linked).

---

## 4. Running

```bash
./build-linux/ZeenkoVNA            # normal start (no device yet)
./build-linux/ZeenkoVNA --sim      # connect the simulator and sweep once, no hardware needed
./build-linux/ZeenkoVNA --run      # continuous sweep
```

Installing into the system (`/usr/local/bin/ZeenkoVNA` + a **ZeenkoVNA** entry in the application
menu):

```bash
sudo cmake --install build-linux --prefix /usr/local
sudo update-desktop-database /usr/local/share/applications 2>/dev/null || true
```

If you have the release package `ZeenkoVNA-linux-x86_64.tar.gz` (it contains `usr/bin/ZeenkoVNA`,
`usr/share/applications/zeenkovna.desktop` and `usr/share/icons/hicolor/…`):

```bash
sudo tar -xzf ZeenkoVNA-linux-x86_64.tar.gz -C /
ZeenkoVNA
```

> The package **links against the system Qt 6**: the target machine needs `libqt6widgets6
> libqt6serialport6 libqt6printsupport6` (Ubuntu: `sudo apt install libqt6widgets6 libqt6serialport6
> libqt6printsupport6`).

UI notes: the window is frameless (it draws its own title bar) — **drag the title bar to move it**,
**resize from the bottom-right grip**, double-click the title bar to maximise. Language and theme
live in `~/.config/ZeenKo/ZeenkoVNA.conf` under `[ui] lang= / theme=` (`auto` follows the system).

---

## 5. Permissions and udev rules (the most important step)

### 5.1 Add your user to the `dialout` group

Serial ports are read/write only for `root` and the `dialout` group by default:

```bash
sudo usermod -aG dialout "$USER"
```

**You must log in again** (log out or reboot; `newgrp dialout` makes it take effect in the current
terminal), then confirm:

```bash
groups | tr ' ' '\n' | grep dialout
```

### 5.2 Install the udev rules

USB IDs of the devices:

| Device | VID:PID | Typical node | Notes |
|---|---|---|---|
| LiteVNA | `04b4:0008` | `/dev/ttyACM0` | Cypress VID (not ST's 0483) |
| nanoVNA-H / H4 | `0483:5740` | `/dev/ttyACM0` | STM32 virtual COM port |
| LibreVNA | `1209:4121` (also seen as `0483:4121` / `0483:564e`) | — (no tty node) | USB bulk interface, accessed through libusb-1.0; the usb rule below is required |
| LibreCAL | `1209:4122` | `/dev/ttyACM1` | pid.codes VID; SCPI over CDC |

Create `/etc/udev/rules.d/99-zeenkovna.rules` (**one rule per line**, udev has no line continuation):

```udev
# ZeenkoVNA: LiteVNA / nanoVNA / LibreVNA / LibreCAL
# MODE+GROUP lets members of dialout read/write directly; TAG+=uaccess gives the logged-in desktop
# user an ACL (systemd/logind); SYMLINK gives a stable name; ID_MM_* keeps ModemManager from probing
# these CDC ports as modems (important, see 5.3).

# LiteVNA (Cypress CDC)            04b4:0008
SUBSYSTEM=="tty", ATTRS{idVendor}=="04b4", ATTRS{idProduct}=="0008", MODE="0660", GROUP="dialout", TAG+="uaccess", SYMLINK+="litevna", ENV{ID_MM_DEVICE_IGNORE}="1", ENV{ID_MM_PORT_IGNORE}="1"

# nanoVNA-H / H4 (STM32 VCP)       0483:5740
SUBSYSTEM=="tty", ATTRS{idVendor}=="0483", ATTRS{idProduct}=="5740", MODE="0660", GROUP="dialout", TAG+="uaccess", SYMLINK+="nanovna", ENV{ID_MM_DEVICE_IGNORE}="1", ENV{ID_MM_PORT_IGNORE}="1"

# LibreCAL (SCPI over CDC)         1209:4122
SUBSYSTEM=="tty", ATTRS{idVendor}=="1209", ATTRS{idProduct}=="4122", MODE="0660", GROUP="dialout", TAG+="uaccess", SYMLINK+="librecal", ENV{ID_MM_DEVICE_IGNORE}="1", ENV{ID_MM_PORT_IGNORE}="1"

# LibreVNA (USB bulk)           1209:4121 / 0483:4121 / 0483:564e
SUBSYSTEM=="usb", ATTR{idVendor}=="1209", ATTR{idProduct}=="4121", MODE="0660", GROUP="dialout", TAG+="uaccess"
SUBSYSTEM=="usb", ATTR{idVendor}=="0483", ATTR{idProduct}=="4121", MODE="0660", GROUP="dialout", TAG+="uaccess"
SUBSYSTEM=="usb", ATTR{idVendor}=="0483", ATTR{idProduct}=="564e", MODE="0660", GROUP="dialout", TAG+="uaccess"

# STM32 DFU bootloader (raw USB device, firmware updater)   0483:df11
SUBSYSTEM=="usb", ATTR{idVendor}=="0483", ATTR{idProduct}=="df11", MODE="0660", GROUP="dialout", TAG+="uaccess"
```

The same file is in the repository — just copy it:

```bash
sudo cp packaging/linux/99-zeenkovna.rules /etc/udev/rules.d/
sudo chmod 644 /etc/udev/rules.d/99-zeenkovna.rules     # a copy from a Windows share carries the execute bit, udev warns about it
```

Apply:

```bash
sudo udevadm control --reload-rules
sudo udevadm trigger --subsystem-match=tty --subsystem-match=usb
# then unplug and replug the device
```

Verify the symlinks and permissions (`crw-rw---- root dialout`):

```bash
ls -l /dev/ttyACM* /dev/litevna /dev/nanovna /dev/librecal
```

### 5.3 Why ModemManager has to be kept away

`ModemManager` probes every new `/dev/ttyACM*` as a modem (AT commands, switching baud rates). That
corrupts the VNA's binary protocol and shows up as a **sweep that stalls, a device that
disconnects, or calibration failures**. The `ID_MM_DEVICE_IGNORE` in the rules already makes it skip
these ports.

If there is still interference and the machine does not use a cellular modem, the simplest fix is to
stop it:

```bash
sudo systemctl disable --now ModemManager
```

### 5.4 `brltty` grabbing the serial port (a common trap)

Some distributions install `brltty` (braille terminal) by default, and it grabs USB serial devices
through udev. Symptom: `lsusb` shows the device but `/dev/ttyACM*` does not appear, or disappears
after a few seconds.

```bash
dmesg | grep -i brltty          # any output means it is the culprit
sudo systemctl stop brltty-udev.service brltty.service
sudo systemctl disable brltty-udev.service brltty.service
# to remove it completely:
sudo apt remove brltty
```

### 5.5 Without udev (restricted environments)

If udev is not available (e.g. a container without root), you can give a single session access (redo
it after replugging the device):

```bash
sudo chown "$USER" /dev/ttyACM0
# or
sudo chmod 666 /dev/ttyACM0
```

---

### AppImage package

After building, run `./tools/make-appimage.sh` to produce
`ZeenkoVNA-<version>-x86_64.AppImage` in the repository root. It bundles Qt 6, libusb and the
xcb/offscreen platform plugins (built on Ubuntu 22.04, glibc 2.35+), so nothing has to be installed —
only the udev rules from section 5.2 are needed for serial/USB access. On systems without FUSE run
it with `--appimage-extract-and-run`.

## 6. Verifying the connection

```bash
# 1) does the system see the device?
lsusb | grep -Ei "04b4:0008|0483:5740|1209:4122|1209:4121|0483:4121|0483:564e"

# 2) did the kernel create a tty node?
dmesg | tail -20 | grep -Ei "cdc_acm|ttyACM"
#   expected something like: cdc_acm 1-1:1.0: ttyACM0: USB ACM device

# 3) permissions
ls -l /dev/ttyACM* /dev/litevna /dev/nanovna /dev/librecal
```

In the app:

1. open the **Device** panel on the right → the **Port** combo box;
2. a nanoVNA (`0483`) shows up as `ttyACM0  (VNA)`; a LiteVNA is a Cypress VID (`04b4`) and is listed
   without the `(VNA)` suffix — pick it anyway;
3. click **Connect** → the header shows model/firmware, **Sweep / Run** appear → sweep.

The hardware smoke tests (`EXCLUDE_FROM_ALL`) can be built and run directly:
`cmake --build build-linux --target tst_librevna_hw tst_librecal_hw tst_ecal_hw`, then
`./build-linux/tst_librevna_hw` (LibreVNA), `./build-linux/tst_librecal_hw /dev/ttyACM0` and
`./build-linux/tst_ecal_hw "" /dev/ttyACM0 FACTORY`.

> **LibreCAL does not appear in the Port list** (so that the VNA's binary commands cannot disturb
> it). It is opened through the **Calibrate → Electronic calibration (LibreCAL)** dialog, and the
> program finds the port by `1209:4122` automatically.

---

## 6b. Firmware update

There are two completely different paths; the app detects them automatically:

| Device state | Path | Notes |
|---|---|---|
| **LiteVNA in bootloader mode** (still in the serial list, model reads `LiteVNA in DFU/bootloader mode`) | **serial bootloader** | the app opens `Firmware update (bootloader)` automatically on connect; pick the official `.bin` to flash; Sweep/Run stay hidden |
| **STM32 ROM DFU** (`0483:df11`, DFU class device, no serial port) | **USB DFU (libusb)** | the Device panel's “Firmware update (DFU)…” button / the menu / the Files panel all open it; with the device plugged in the panel shows `DFU devices: 1` |

The steps below are for the **USB DFU (`0483:df11`)** path; the LiteVNA serial bootloader does **not**
need the DFU udev rule (it is an ordinary serial device that only needs `dialout` access).

### 6b.1 USB DFU (STM32 ROM bootloader)

On Linux this uses **libusb-1.0** (the same `dfuse.cpp` protocol code as the Windows WinUSB path);
there is no extra daemon.

1. install the dependency: `sudo apt install libusb-1.0-0-dev` (the build finds `libusb-1.0` through
   pkg-config);
2. install the udev rules (section 5.2; the `0483:df11` line is the DFU one — DFU mode has **no
   serial node**, so that rule matches `SUBSYSTEM=="usb"`, not `tty`);
3. put the device into DFU mode: hold the nanoVNA-H/H4 knob/button while powering up, or run `dfu`
   in the device shell; the same for LiteVNA (its screen stays blank);
4. `lsusb` should show `0483:df11 STMicroelectronics STM32 BOOTLOADER`;
5. in the app there are three entry points: the **Device panel's “Firmware update (DFU)…” button**
   (showing `DFU devices: N` live next to it), the same button in the Files panel, or the menu
   **☰ → Device → Firmware update (DFU)…**; pick the device and the `.dfu/.hex/.bin` file, then
   start the upload. When the device enters DFU mode the dialog **pops up automatically** (within
   2.5 s), so nothing has to be clicked manually.

Troubleshooting:

```bash
lsusb | grep 0483:df11                     # is the device there?
ls -l /dev/bus/usb/*/*                     # permissions (should be crw-rw---- root dialout)
sudo ../../build-linux/ZeenkoVNA             # try once as root; if that works it is a udev permission issue
```

> Note: a device in DFU mode **never appears in the Port combo box** (that list is serial ports).
> After the update the device restarts into normal mode automatically; if it does not, replug it.

## 7. Troubleshooting

| Symptom | Cause / fix |
|---|---|
| `Permission denied`, port cannot be opened | not in the `dialout` group, or not logged in again; check with `groups` |
| No device in the Port list | udev rules not active (`udevadm control --reload-rules` then replug); or grabbed by ModemManager / brltty |
| A sweep stalls, the device disconnects | ModemManager probing → see 5.3 |
| Device is found on plug-in but disappears after a few seconds | brltty → see 5.4 |
| Chinese/Japanese/Korean text shows as boxes | missing CJK fonts: `sudo apt install fonts-noto-cjk` |
| Startup log says `Could not find the Qt platform plugin "wayland"` | harmless, Qt fell back to X11; install `qt6-wayland` for native Wayland |
| No device in the DFU dialog | not in DFU mode, or missing the `0483:df11` udev rule; check `lsusb \| grep df11` |
| Text too small on high-DPI screens | `QT_SCALE_FACTOR=1.5 ZeenkoVNA`, or use the desktop's scaling |
| Window cannot be dragged | drag the **top title bar**; the frameless window has no system title bar. Double-click the title bar to maximise and use the bottom-right grip to resize |

---

## 8. Building / trying the UI in WSL2 on Windows (optional)

Ubuntu 24.04 is the easiest option (no dual boot needed). Install Qt 6 and the fonts as in section 2
inside WSL, then build like on any Linux:

```bash
sudo apt install build-essential cmake pkg-config qt6-base-dev libqt6serialport6-dev \
    libgl1-mesa-dev libusb-1.0-0-dev fonts-noto-cjk
./build-linux.sh
./build-linux/ZeenkoVNA --sim          # the window appears on the Windows desktop through WSLg
```

The source can live in `/mnt/c`; keeping the build directory on the Linux side (for example
`build-linux/`) is faster.

To connect **real hardware** inside WSL, forward the USB device with
[usbipd-win](https://github.com/dorssel/usbipd-win):

```powershell
# Windows (administrator)
winget install usbipd
usbipd list                       # find the VNA's busid
usbipd bind   --busid <busid>
usbipd attach --wsl --busid <busid>
```

```bash
# inside WSL
ls -l /dev/ttyACM*               # once it appears, add dialout access as in section 5
```

---

## 9. Differences from the Windows build

- **Firmware update (DFU) works on both platforms**: Windows uses SetupAPI +
  WinUSB/libusb0/libusbK/STTub30 (`src/dfu/dfuusb.cpp`), Linux uses libusb-1.0
  (`src/dfu/dfuusb_libusb.cpp`); the DfuSe protocol (erase/write/verify) is shared in
  `src/dfu/dfuse.cpp`.
- There is no Win32 `WM_NCHITTEST`/`WM_NCCALCSIZE` handling; dragging the title bar and the
  bottom-right resize grip are implemented in plain Qt with the same behaviour, but the window has
  no native resize border along its edges (only the bottom-right grip).
- The icons come from the Qt resource (`:/icons/…`), the same set as on Windows; the install step
  also adds the `.desktop` file and hicolor icons.
- **The LibreVNA USB bulk transport works on both platforms**: Windows uses WinUSB, Linux/macOS use
  libusb-1.0 (both branches live in `src/core/winusb.cpp`); the protocol, calibration and firmware
  code is shared in `src/core/librevna/`. On Linux no kernel driver is needed, but the
  `libusb-1.0` runtime and the `1209:4121` usb udev rule from section 5.2 are — without them the
  device does not appear in the Port list.
