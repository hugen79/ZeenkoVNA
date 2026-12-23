# 在 Linux 上构建、运行与连接设备

本文覆盖：依赖安装 → 构建 → 运行 → **串口权限与 udev 规则（LiteVNA / nanoVNA / LibreVNA / LibreCAL）** → 验证 → 常见问题。

> English version: [LINUX-EN.md](LINUX-EN.md)

实测环境：Ubuntu 24.04（x86_64）、GCC 13.3、Qt 6.4.2、CMake 3.28 —— `ctest` 全过，界面在 WSLg 下验证正常。

> 项目结构、各模块职责见 [README.md](../README.md)；使用说明见 [USER-GUIDE-ZH.md](USER-GUIDE-ZH.md)。

---

## 1. 支持情况

| 功能 | Linux | 说明 |
|---|---|---|
| 构建 | ✅ | `build-linux.sh` 一条命令 |
| 串口设备（扫描/校准/端口延伸/TDR…） | ✅ | 走 `Qt6::SerialPort`，设备是 `/dev/ttyACM*` |
| LiteVNA / nanoVNA-H / nanoVNA-H4 | ✅ | 见第 5 节权限与规则 |
| LibreVNA（双端口，USB 批量） | ✅ | 走 **libusb-1.0**（`src/core/winusb.cpp` 的非 Windows 分支；Windows 走 WinUSB），需要 `libusb-1.0-0-dev` 构建依赖和 `1209:4121` 的 udev 规则（见第 5 节） |
| LibreCAL 电子校准 | ✅ | 它也是 **CDC 串口**（SCPI），不是 libusb |
| 固件升级（DFU） | ✅ | 通过 libusb-1.0（需要 `libusb-1.0-0-dev` + DFU 的 udev 规则） |
| 图标 / 桌面项 | ✅ | `cmake --install` 会装 `.desktop` + hicolor 图标 |

---

## 2. 安装依赖

**Debian / Ubuntu 22.04+**

```bash
sudo apt update
sudo apt install -y build-essential cmake pkg-config \
    qt6-base-dev libqt6serialport6-dev libgl1-mesa-dev qt6-base-dev-tools \
    libusb-1.0-0-dev fonts-noto-cjk
```

**Fedora**

```bash
sudo dnf install -y gcc-c++ cmake pkgconf-pkg-config qt6-qtbase-devel qt6-qtserialport-devel \
    mesa-libGL-devel libusbx-devel google-noto-sans-cjk-fonts
```

**Arch**

```bash
sudo pacman -S --needed base-devel cmake pkgconf qt6-base qt6-serialport libusb noto-fonts-cjk
```

可选：

| 包 | 作用 |
|---|---|
| `qt6-wayland` | 原生 Wayland；不装也能跑（Qt 回退 X11），日志里那条 `Could not find the Qt platform plugin "wayland"` 无害 |
| `libqt6opengl6` 等 | 一般随 `qt6-base-dev` 装上 |

> Qt 需要 **6.2 或更新**（本机实测 6.4.2，Windows 侧是 6.10.3）；C++ 编译器要支持 **C++20**。

---

## 3. 构建

```bash
cd ZeenkoVNA

./build-linux.sh                # 配置 + 构建 + ctest
./build-linux.sh --no-tests     # 只构建
./build-linux.sh --install DESTDIR=/tmp/appdir   # 暂存安装（AppImage 那种布局）
```

等价的手动步骤：

```bash
cmake -S . -B build-linux -DCMAKE_BUILD_TYPE=Release
cmake --build build-linux --parallel "$(nproc)"
ctest --test-dir build-linux --output-on-failure
```

产物：`build-linux/ZeenkoVNA`（ELF64 x86-64）。

### 3b. ARM（树莓派 / 其它 SBC）交叉编译

在 x86_64 的 Debian/Ubuntu（本机用 WSL2 Ubuntu 24.04）上交叉编译，直接使用发行版自带的 Qt 6，
不需要自己编译 Qt：

```bash
sudo tools/build-linux-arm.sh arm64              # aarch64：Pi OS 64-bit、Ubuntu/Debian arm64
sudo tools/build-linux-arm.sh armhf --package    # 32 位：Pi OS armhf
```

脚本做的事：

1. 安装 `g++-aarch64-linux-gnu` / `g++-arm-linux-gnueabihf`、`pkg-config` 和宿主机的 Qt 工具
   （moc/rcc，来自 `qt6-base-dev-tools`）；
2. 把 `/etc/apt/sources.list.d/ubuntu.sources` 限定为 amd64，并新增 `ports.ubuntu.com`（ARM 软件包
   在 ports 而不是主镜像），`dpkg --add-architecture arm64/armhf`；
3. 用 `apt-get install --download-only` 下载目标架构的 `qt6-base-dev`、`libqt6serialport6-dev`、
   `libusb-1.0-0-dev`，只把 **目标架构** 的 .deb 解包到 `/opt/zeenkovna-sysroot-<arch>`（宿主机的
   软件包不受影响）；
4. 用 `tools/linux-arm-toolchain.cmake` 配置（`ZEENKO_TRIPLE` / `ZEENKO_SYSROOT` 环境变量，
   `QT_HOST_PATH=/opt/zeenkovna-host-qt` 指向宿主机 moc/rcc 的符号链接前缀）；
5. 构建 `build-linux-<arch>/ZeenkoVNA`；`--package` 时打包
   `dist-linux/ZeenkoVNA-linux-<arch>.tar.gz`（`usr/bin` + `.desktop` + 图标，`tar -xzf … -C /` 安装）。

产物验证：

```bash
file build-linux-arm64/ZeenkoVNA   # ELF 64-bit LSB pie executable, ARM aarch64 …
file build-linux-armhf/ZeenkoVNA   # ELF 32-bit LSB pie executable, ARM, EABI5 …
```

目标机上仍然需要系统 Qt 6 运行库（`libqt6widgets6 libqt6serialport6 libqt6printsupport6` 等，
和 x86_64 包一样是动态链接）。

---

## 4. 运行

```bash
./build-linux/ZeenkoVNA            # 正常启动（先不连设备）
./build-linux/ZeenkoVNA --sim      # 连内置模拟器并扫一次，纯软件试用
./build-linux/ZeenkoVNA --run      # 连续扫描
```

安装到系统（`/usr/local/bin/ZeenkoVNA` + 应用菜单里的 **ZeenkoVNA**）：

```bash
sudo cmake --install build-linux --prefix /usr/local
sudo update-desktop-database /usr/local/share/applications 2>/dev/null || true
```

如果你拿到的是发布包 `ZeenkoVNA-linux-x86_64.tar.gz`（内含 `usr/bin/ZeenkoVNA`、
`usr/share/applications/zeenkovna.desktop`、`usr/share/icons/hicolor/…`）：

```bash
sudo tar -xzf ZeenkoVNA-linux-x86_64.tar.gz -C /
ZeenkoVNA
```

> 该包**动态链接系统 Qt 6**：目标机需装 `libqt6widgets6 libqt6serialport6
> libqt6printsupport6`（Ubuntu：`sudo apt install libqt6widgets6 libqt6serialport6 libqt6printsupport6`）。

界面说明：窗口是无边框的（自带标题栏），**拖动标题栏移动窗口**，**右下角小三角缩放**，双击标题栏最大化。
语言/主题在 `~/.config/ZeenKo/ZeenkoVNA.conf` 的 `[ui] lang= / theme=`（`auto` 表示跟随系统）。

---

## 5. 权限与 udev 规则（这一步最关键）

### 5.1 把用户加入 `dialout` 组

串口默认只有 `root` 和 `dialout` 组可读写：

```bash
sudo usermod -aG dialout "$USER"
```

**必须重新登录**（注销或重启；当前终端可以用 `newgrp dialout` 临时生效），然后确认：

```bash
groups | tr ' ' '\n' | grep dialout
```

### 5.2 安装 udev 规则

各设备的 USB ID：

| 设备 | VID:PID | 典型节点 | 备注 |
|---|---|---|---|
| LiteVNA | `04b4:0008` | `/dev/ttyACM0` | Cypress VID（不是 ST 的 0483） |
| nanoVNA-H / H4 | `0483:5740` | `/dev/ttyACM0` | STM32 虚拟串口 |
| LibreVNA | `1209:4121`（也出现过 `0483:4121` / `0483:564e`） | —（无 tty 节点） | USB 批量接口，经 libusb-1.0 访问；必须装下面的 usb 规则 |
| LibreCAL | `1209:4122` | `/dev/ttyACM1` | pid.codes VID；SCPI over CDC |

创建 `/etc/udev/rules.d/99-zeenkovna.rules`（**每行一条规则**，udev 不支持续行）：

```udev
# ZeenkoVNA: LiteVNA / nanoVNA / LibreCAL
# MODE+GROUP 让 dialout 组成员直接读写；TAG+=uaccess 让当前登录的桌面用户也能用（systemd/logind）；
# SYMLINK 给出稳定名字；ID_MM_* 让 ModemManager 不要把这些 CDC 端口当调制解调器探查（重要，见 5.3）。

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

仓库里已经放好这个文件，直接复制即可：

```bash
sudo cp packaging/linux/99-zeenkovna.rules /etc/udev/rules.d/
sudo chmod 644 /etc/udev/rules.d/99-zeenkovna.rules     # 从 Windows 共享拷贝过来会带可执行位，udev 会告警
```

生效：

```bash
sudo udevadm control --reload-rules
sudo udevadm trigger --subsystem-match=tty --subsystem-match=usb
# 然后重新插拔设备
```

验证符号链接与权限（`crw-rw---- root dialout`）：

```bash
ls -l /dev/ttyACM* /dev/litevna /dev/nanovna /dev/librecal
```

### 5.3 为什么要屏蔽 ModemManager

`ModemManager` 会把每个新出现的 `/dev/ttyACM*` 当调制解调器探测（发 `AT`、切换波特率），
这会让 VNA 的二进制协议错位，表现为**扫描卡住/设备掉线/校准失败**。规则里的
`ID_MM_DEVICE_IGNORE` 已经让它跳过这些端口。

如果仍然有干扰，且这台机器不用蜂窝网卡，最省事的做法是直接停掉：

```bash
sudo systemctl disable --now ModemManager
```

### 5.4 `brltty` 抢串口（常见坑）

部分发行版默认装的 `brltty`（盲文终端）会通过 udev 抓 USB 串口设备。现象是
`lsusb` 能看到设备，但 `/dev/ttyACM*` 不出现，或出现后几秒钟消失。

```bash
dmesg | grep -i brltty          # 有输出就是它
sudo systemctl stop brltty-udev.service brltty.service
sudo systemctl disable brltty-udev.service brltty.service
# 彻底一点：
sudo apt remove brltty
```

### 5.5 只读/受限环境

如果不能用 udev（例如无 root 的容器），可以给单个会话开权限（设备重插后需重做）：

```bash
sudo chown "$USER" /dev/ttyACM0
# 或
sudo chmod 666 /dev/ttyACM0
```

---

### AppImage 包

构建完成后运行 `./tools/make-appimage.sh`，会在仓库根目录生成
`ZeenkoVNA-<版本>-x86_64.AppImage`。它自带 Qt 6、libusb 和 xcb/offscreen 平台插件，不需要安装
（在 Ubuntu 22.04 上构建，glibc 2.35 及以上的系统可运行）；
只需要 5.2 节里对应的 udev 规则（串口/LibreVNA 的 USB 权限）。没有 FUSE 的环境用
`--appimage-extract-and-run` 运行。

## 6. 验证连接

```bash
# 1) 设备是否被系统识别
lsusb | grep -Ei "04b4:0008|0483:5740|1209:4122|1209:4121|0483:4121|0483:564e"

# 2) 内核是否创建了 tty 节点
dmesg | tail -20 | grep -Ei "cdc_acm|ttyACM"
#   期望类似：cdc_acm 1-1:1.0: ttyACM0: USB ACM device

# 3) 权限
ls -l /dev/ttyACM* /dev/litevna /dev/nanovna /dev/librecal
```

在 App 里：

1. 打开右侧 **Device** 面板 → **Port** 下拉；
2. nanoVNA（`0483`）会显示成 `ttyACM0  (VNA)`；LiteVNA 是 Cypress VID（`04b4`），会列在下面但**没有
   `(VNA)` 后缀**，选它即可；
3. 点 **Connect** → 顶部显示型号/固件，右侧出现 **Sweep / Run** → 扫描。

> **LibreCAL 不会出现在 Port 列表里**（避免用 VNA 的二进制命令把它打乱）。它是通过
> **Calibrate → Electronic calibration (LibreCAL)** 对话框单独打开的，程序按 `1209:4122` 自动找端口。

---

## 6b. 固件升级

有两条完全不同的路径，App 都会自动识别：

| 设备状态 | 走哪条路 | 说明 |
|---|---|---|
| **LiteVNA 在 bootloader 模式**（仍出现在串口列表里，型号显示 `LiteVNA in DFU/bootloader mode`）| **串口 bootloader** | 连接后 App 自动弹出 `Firmware update (bootloader)`，选官方 `.bin` 即可烧写；Sweep/Run 会隐藏 |
| **STM32 ROM DFU**（`0483:df11`，DFU 类设备，没有串口）| **USB DFU（libusb）** | 设备面板的「固件更新（DFU）...」按钮 / 菜单 / 文件面板都能打开；设备一插上，面板会显示 `DFU 设备：1` |

下面的步骤是 **USB DFU（0483:df11）** 那条路需要的；LiteVNA 串口 bootloader **不需要** udev 的 DFU 规则
（它就是普通串口设备，只要 `dialout` 权限）。

### 6b.1 USB DFU（STM32 ROM bootloader）

Linux 下走 **libusb-1.0**（和 Windows 的 WinUSB 路径同一套 `dfuse.cpp` 协议代码），没有额外的守护进程。

1. 装依赖：`sudo apt install libusb-1.0-0-dev`（构建时用 pkg-config 找 `libusb-1.0`）；
2. 装 udev 规则（第 5.2 节，其中 `0483:df11` 那条是 DFU 用的；DFU 模式**没有串口节点**，
   所以那条匹配的是 `SUBSYSTEM=="usb"`，不是 `tty`）；
3. 让设备进入 DFU 模式：nanoVNA-H/H4 按住旋钮/按键上电，或在设备 shell 里执行 `dfu`；
   LiteVNA 同理（进入后屏幕不再显示界面）；
4. `lsusb` 应能看到 `0483:df11 STMicroelectronics STM32 BOOTLOADER`；
5. App 里三个入口都可以：**设备面板的「固件更新（DFU）...」按钮**（旁边实时显示 `DFU 设备：N`）、
   「文件」面板的同名按钮、或菜单 **☰ → Device → Firmware update (DFU)...**；
   选设备、选 `.dfu/.hex/.bin` → 开始上传。
   设备一进入 DFU 模式，App 会**自动弹出**这个对话框（2.5 s 内），不需要手动点。

排查：

```bash
lsusb | grep 0483:df11                     # 设备在不在
ls -l /dev/bus/usb/*/*                     # 权限（应为 crw-rw---- root dialout）
sudo ../../build-linux/ZeenkoVNA             # 以 root 试一次，能连上就是 udev 权限问题
```

> 注意：DFU 模式下的设备**不会出现在 App 的 Port 下拉框里**（那是串口列表）。升级完成后设备
> 会自动重启回正常模式；如果没重启，拔插一次。

## 7. 常见问题

| 现象 | 原因 / 处理 |
|---|---|
| `Permission denied`、端口打不开 | 没进 `dialout` 组，或没重新登录；`groups` 确认 |
| Port 列表里没有设备 | udev 规则未生效（`udevadm control --reload-rules` 后重插）；或被 ModemManager / brltty 占用 |
| 一扫就卡住、设备掉线 | ModemManager 探测 → 见 5.3 |
| 插上能找到，几秒后消失 | brltty → 见 5.4 |
| 中文/日文/韩文全是方框 | 缺 CJK 字体：`sudo apt install fonts-noto-cjk` |
| 启动日志 `Could not find the Qt platform plugin "wayland"` | 无害，已回退 X11；想用原生 Wayland 装 `qt6-wayland` |
| DFU 对话框里找不到设备 | 没进 DFU 模式，或缺 `0483:df11` 的 udev 规则；`lsusb \| grep df11` 确认 |
| 高 DPI 下字太小 | `QT_SCALE_FACTOR=1.5 ZeenkoVNA`，或用桌面环境的缩放 |
| 窗口拖不动 | 拖**顶部标题栏**；无边框窗口没有系统标题栏。也支持双击标题栏最大化、右下角缩放 |

---

## 8. 在 Windows 上用 WSL2 构建 / 试界面（可选）

最省事的是 Ubuntu 24.04（无需装双系统）；在 WSL 里按本文第 2 节装好 Qt 6 与字体，然后像普通
Linux 一样构建：

```bash
sudo apt install build-essential cmake pkg-config qt6-base-dev libqt6serialport6-dev \
    libgl1-mesa-dev libusb-1.0-0-dev fonts-noto-cjk
./build-linux.sh
./build-linux/ZeenkoVNA --sim          # 窗口通过 WSLg 显示在 Windows 桌面上
```

源码可以放在 `/mnt/c`，构建目录放在 Linux 侧（例如 `build-linux/`）性能更好。

要在 WSL 里接**真机**，用 [usbipd-win](https://github.com/dorssel/usbipd-win) 把 USB 设备转发进去：

```powershell
# Windows（管理员）
winget install usbipd
usbipd list                       # 找到 VNA 的 busid
usbipd bind   --busid <busid>
usbipd attach --wsl --busid <busid>
```

```bash
# WSL 内
ls -l /dev/ttyACM*               # 出现后按第 5 节加 dialout 权限
```

---

## 9. 与 Windows 版的差异

- **固件升级（DFU）两个平台都支持**：Windows 走 SetupAPI + WinUSB/libusb0/libusbK/STTub30
  （`src/dfu/dfuusb.cpp`），Linux 走 libusb-1.0（`src/dfu/dfuusb_libusb.cpp`），
  DfuSe 协议（擦除/写入/校验）两边共用 `src/dfu/dfuse.cpp`。
- 无 Win32 的 `WM_NCHITTEST`/`WM_NCCALCSIZE` 处理；拖动标题栏与右下角缩放改为纯 Qt 实现，
  行为一致，但窗口边缘没有原生 resize 边框（只有右下角）。
- 图标来自 Qt 资源（`:/icons/…`），与 Windows 同一套；安装时另外装 `.desktop` 和 hicolor 图标。
- **LibreVNA 的 USB 批量传输两个平台都支持**：Windows 走 WinUSB，Linux/macOS 走 libusb-1.0
  （都在 `src/core/winusb.cpp`，`#ifdef _WIN32` 的两个分支），协议、校准、固件升级共用
  `src/core/librevna/`。Linux 上不需要内核驱动，但需要 `libusb-1.0` 运行库和 5.2 节里
  `1209:4121` 的 usb udev 规则，否则设备不会出现在 Port 列表里。
