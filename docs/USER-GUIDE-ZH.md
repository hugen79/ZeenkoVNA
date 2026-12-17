# ZeenkoVNA 使用说明书

适用版本：ZeenkoVNA 1.0（Qt 6 / C++20 桌面版）。

适用设备：nanoVNA-H / nanoVNA-H4、LiteVNA、**LibreVNA（双端口）**、
**LibreCAL（电子校准模块）**、内置模拟器

- 本说明书的 PDF 版本：[USER-GUIDE-ZH.pdf](USER-GUIDE-ZH.pdf)
- English user guide: [USER-GUIDE-EN.md](USER-GUIDE-EN.md)（PDF：[USER-GUIDE-EN.pdf](USER-GUIDE-EN.pdf)）
- Linux 编译/部署说明：[LINUX.md](LINUX.md)（英文：[LINUX-EN.md](LINUX-EN.md)）
- 项目说明与构建：[../README.md](../README.md)

---

## 目录

1. [软件概览](#1-软件概览)
2. [支持的硬件与能力矩阵](#2-支持的硬件与能力矩阵)
3. [安装与首次启动](#3-安装与首次启动)
4. [连接设备](#4-连接设备)
5. [界面总览](#5-界面总览)
6. [激励（Stimulus）：扫描设置](#6-激励stimulus扫描设置)
7. [显示（Display）：迹线、刻度、存储、TDR](#7-显示display迹线刻度存储tdr)
8. [标记（Markers）](#8-标记markers)
9. [测量（Measure）：分析与极限测试](#9-测量measure分析与极限测试)
10. [校准（Calibrate）](#10-校准calibrate)
11. [设备页（Device）](#11-设备页device)
12. [固件更新](#12-固件更新)
13. [文件（Files）：导出、导入、设置、语言](#13-文件files导出导入设置语言)
14. [内置模拟器](#14-内置模拟器)
15. [快捷键与鼠标操作](#15-快捷键与鼠标操作)
16. [疑难排查](#16-疑难排查)
17. [附录](#17-附录)

---

## 1. 软件概览

ZeenkoVNA 是一套面向业余与工程用途的矢量网络分析仪上位机，用 Qt 6 原生实现（不是网页套壳）。
设备协议、校准算法与分析功能移植自 DiSlord/NanoVNA-App 与 WebVNA。

核心能力：

- 一台电脑同时支持四大类设备：nanoVNA-H/H4（串口文本协议）、LiteVNA（二进制协议）、
  **LibreVNA（USB 批量传输，真正的双端口 S11/S21/S12/S22）**、**LibreCAL 电子校准模块**。
- 27 种迹线格式、矩形图/Smith 图/叠加图、最多 8 条迹线分布在 4 个图表槽、每条迹线独立刻度。
- 完整校准链：单端口 SOL/SOLT、**双端口 12 项 SOLT**、**LibreCAL 电子校准**、端口延伸、
  每设备系列独立校准槽、设备自身校准。
- 标记、分析（驻波/谐振/L 型匹配/滤波器/晶体/电缆/LC）、极限测试、Touchstone/CSV 导出、
  固件更新（DFU / 串口 bootloader / `.vnafw`）。
- 内置模拟器与「LibreVNA 演示」，没有硬件也能走通全部流程。

---

## 2. 支持的硬件与能力矩阵

| 设备 | 连接方式 | 最大点数 | 频率范围 | 专属功能 |
|---|---|---|---|---|
| nanoVNA-H | USB 串口（`ch>` 文本协议） | 101 | 10 kHz – 1.5 GHz（可手输到 2 GHz） | 中频带宽（固件菜单）、功率 0–3、`capture` 截图、`time` 设置时钟、固件 ≥7.0.1 可用掩码 `scan` 取设备校准数据、STM32 **DFU** 升级 |
| nanoVNA-H4 | 同上 | 401 | 同上 | 同上，屏幕 480×320 |
| LiteVNA | USB CDC（二进制协议） | 65535 | 10 kHz – 6.3 GHz | 中频平均、双段功率、通道模式、电池电压、RTC 寄存器、`0xEE` 截图、串口 bootloader 升级、设备校准（`DATA_MODE 3`） |
| **LibreVNA** | **USB 批量传输（Windows 用 WinUSB，Linux/macOS 用 libusb-1.0，协议 14）** | **4501** | **10 MHz – 6 GHz** | **双端口四参数测量；中频带宽（按设备上报范围，常见 100 Hz–50 kHz）；输出功率；MCU 温度；12 项 SOLT 校准；待机触发扫描；`.vnafw` 升级** |
| **LibreCAL** | **USB CDC（SCPI）** | — | — | **电子校准模块：单端口（Open/Short/Load）与双端口（12 项）电子校准，读取模块自带系数集（如 FACTORY）** |
| 内置模拟器 | 无 | 201 | 按设置 | 合成被测件，含「LibreVNA 演示」双端口模拟 |

界面会按当前设备裁剪：连上真机后设备页不再显示模拟器相关控件；nanoVNA 不显示 LibreVNA 的
功率/温度行；LibreVNA 不显示电池、截图、时钟；处于 bootloader 的设备只留下固件更新入口。

---

## 3. 安装与首次启动

### Windows（推荐）

1. 解压 `ZeenkoVNA-1.2-win64.7z` 到任意目录（不要放在需要管理员权限的路径）。
   Windows 11 的文件资源管理器可直接打开 7z；较早的系统用 [7-Zip](https://www.7-zip.org/) 解压。
2. 双击 `ZeenkoVNA.exe`。首次启动会创建配置（注册表 `HKCU\Software\ZeenKo\ZeenkoVNA`）。
3. nanoVNA/LiteVNA 首次连接时 Windows 会自动装好 USB 串口驱动；**LibreVNA 的 WinUSB 驱动通常由 Windows 自带**（设备会自行绑定），一般无需另装；只有当设备管理器里把它显示成未知设备时，才需要安装 LibreVNA 官方软件包中的驱动。

### Linux

见 [LINUX.md](LINUX.md)：安装 Qt 6 依赖、编译、把 `packaging/linux/99-zeenkovna.rules` 拷到
`/etc/udev/rules.d/`（覆盖 nanoVNA / LiteVNA / **LibreVNA** / LibreCAL 的权限）。发布包还提供
AppImage（`ZeenkoVNA-<版本>-linux-x86_64.AppImage`），`chmod +x` 后可直接运行，不需要安装，但仍需上面的 udev 规则。

### 命令行参数与环境变量

| 参数 / 变量 | 作用 |
|---|---|
| `--sim` | 启动后连接内置模拟器并扫一次（`--sim --run` 则连续扫描，可当演示用） |
| `ZEENKOVNA_AUTOCONNECT=auto` | 启动后自动打开第一个可识别的设备 |
| `ZEENKOVNA_PROFILE=<名>` | 使用独立的配置档（调试/测试用） |
| `ZEENKOVNA_LOG_TIMING=1` | 控制台输出每帧绘制/扫描耗时（排查卡顿用） |

---

## 4. 连接设备

1. 打开**设备页**（右侧竖排按钮中的 **Device/设备**）。
2. **Port** 下拉框列出：
   - `COMx (VNA)`：nanoVNA / LiteVNA 串口；
   - `LibreVNA (USB) · 序列号`：LibreVNA；
   - 其它串口：普通串口（通常不用选）。
   LibreCAL 的端口不会出现在这里（避免误把二进制 VNA 命令发给它）。
3. 点 **Connect/连接**。连接成功后：
   - 顶栏显示型号与固件版本（LibreVNA 还会显示点数/记录数）；
   - 设备页显示型号、固件、硬件版本、协议版本、序列号、链路计数器；
   - 只有该设备支持的设置行才会出现。
4. 再次点击 **断开/Disconnect** 断开。拔线会自动回到未连接状态。

> **LibreVNA 协议版本不匹配**：如果设备固件比本软件旧/新，软件不会驱动它扫描，而是提示更新
> 固件，并可直接打开固件更新窗口（见第 12 节）。这是有意的：刺激命令带版本号，乱发会写坏配置。

---

## 5. 界面总览

![ZeenkoVNA 主窗口：顶栏、矩形图、右侧七个面板按钮、底部标记表格与分析面板](images/main.png)


- 右侧七个面板按钮的行为与 WebVNA 一致：点开一个会关闭其它，按钮高亮表示当前面板。
  面板是独立的小窗口，可以拖出、浮动、调整大小。
- 顶栏的**校准角标**点一下会打开校准面板，颜色含义：
  - 绿色：逐点应用（与校准网格完全一致）；
  - 黄色：插值 / 设备校准 / 尚未应用；
  - 红色：未校准、已关闭，或超出校准范围外推。
- 图表的表头工具条：**PNG**（保存该图）、**▣/❐**（占满图表区/还原）、**⛶**（全屏，`Esc` 退出）。
  矩形图表还有刻度工具：迹线选择、`−`/`+`（1-2-5 刻度/格）、`▲`/`▼`（整体上/下移）、**Auto**。

---

## 6. 激励（Stimulus）：扫描设置

![激励面板：起始/终止、中心/跨度、点数、模式、扫描平均与频段预设](images/panel1.png)

| 控件 | 说明 |
|---|---|
| 模式 | **起始/终止**、**中心/跨度**、**CW（零跨度）** |
| 起始/终止、中心/跨度、CW 频率 | 单位 MHz；越界会被夹到设备能力范围（例如 nanoVNA 不能超过 2 GHz） |
| 点数 | 受设备上限约束（H 101 / H4 401 / LiteVNA 65535 / LibreVNA 4501） |
| **Sweep averaging** | 软件侧多次扫描平均（1/2/4/8/16/32），任何设备都可用，代价是刷新变慢 |
| **扫描 / Sweep** | 单次扫描 |
| **运行 / Continuous** | 连续扫描（LibreVNA 使用待机触发，逐轮抓取整帧） |
| **Band presets** | 业余波段（160 m…23 cm）、ISM/LoRa 433、868、915、GPS L1、Wi-Fi 2.4/5、HF 1–30 MHz、Full range 等，一键设置频率范围 |

扫描前软件会做**参数校验**：跨度是否为正、步进是否会被量化成 0 Hz、点数是否超过设备上限等，
不合法会直接提示而不是发一串设备看不懂的命令。

---

## 7. 显示（Display）：迹线、刻度、存储、TDR

![显示面板：布局、8 条迹线的通道/格式/图表槽/颜色、刻度、存储槽、参考文件与 TDR](images/panel2.png)

### 7.1 布局与迹线

- **Layout**：单图、左右、上下、上二下一、上一下二、左二右一、左一右二、四图（2×2）。
- 最多 8 条迹线（TR1–TR8），每条可选：
  - **通道**：S11 / S21（双端口设备还有 S12 / S22）；
  - **图表槽**：C1–C4 或关闭；
  - **格式**：27 种（LOGMAG、SWR、PHASE、展开相位、DELAY、SMITH、POLAR、LINEAR、REAL、IMAG、
    R、X、|Z|、Q、串联/并联 L/C、G、B、|Y|、回波损耗、失配损耗、增益等）；
  - **颜色**、**自动刻度**或**刻度/格 + 参考值 + 参考位置**（每条迹线独立）。
- 一个图表槽里如果同时有矩形迹线和圆形（SMITH/POLAR）迹线，会自动变成**叠加图**：
  圆图叠在矩形图上。

### 7.2 存储迹线（Memory A–D）与数学

- **Store A/B/C/D**：把当前迹线存到对应存储槽；**Clear** 清除。
- **TRn shows**：数据 / 数据+存储 / 仅存储；**Normalize** 归一化、**Normalize peak** 峰值归一化，
  可减去存储迹线（用于看变化量）。

### 7.3 参考文件

**Reference files → Import .s1p/.s2p…** 可以把测量文件作为**参考曲线**叠加显示（虚线），
用于和当前测量对比。要把它当作"迹线数据"使用，请改用模拟器回放（见第 14 节）。

### 7.4 时域（TDR / DTF）

- 变换类型：低通冲激、低通阶跃、带通；
- 窗口：最小（矩形）、正常（Kaiser 6）、最大（Kaiser 13）；
- X 轴可选时间或距离，需要填写**速度因子**；最大距离填 0 表示全部；
- 低通模式要求扫描从接近 0 Hz 开始且频率等间隔，否则软件会提示。

### 7.5 其它

- **Logarithmic frequency axis**：对数频率轴（菜单 `View` 里也有）。
- 图表右上角的编号角标（C1…C4）表示第几个图表槽。

---

## 8. 标记（Markers）

![标记面板：M1–M8、频率、跟踪、搜索与操作](images/panel3.png)

- 最多 8 个标记（M1–M8）。开启后曲线上的标记是**倒三角**，尖角贴住曲线，颜色与该迹线一致；
  当前激活标记是实心，其它是空心。
- **频率**：直接输入数字按 MHz 解释，也可带 `kHz` / `MHz` / `GHz` 后缀。
- **步进**：`◀ ▶` 按扫描点移动一个点；也可以直接拖动。
- **跟踪（Tracking）**：无 / 最大 / 最小 / 峰值左/右 / 谷值左/右，可跟随每次扫描自动寻找。
- **搜索（Search）**：Max / Min / Peak left / Peak right / Valley left / Valley right。
- **Δ 参考（Δ ref）**：打开后其它标记显示相对参考标记的差值。
- **操作（Operations）**：`→ Start / → Stop / → Centre / → Span / → E-delay`，
  把当前标记频率写回扫描设置或把群延迟加到电延迟上。
- **全部关闭（All off）**：一次关掉所有标记。
- 底部**标记表格**每个开启的迹线一列，显示该标记处的值；点击行可切换激活标记。

### 鼠标操作（矩形图与 Smith 图都支持）

| 操作 | 效果 |
|---|---|
| 单击标记三角 | 选中该标记（成为激活标记） |
| 拖动标记 | 把激活标记移动到最近的扫描点 |
| 双击图表 | 在最近扫描点放置激活标记 |
| 右键图表 | 标记菜单（添加/删除标记等） |
| 悬停（矩形图） | 十字线读数 |

---

## 9. 测量（Measure）：分析与极限测试

![测量面板：分析模式与极限测试](images/panel4.png)

**分析模式**（每次扫描后自动重算，结果显示在分析面板）：

| 模式 | 输出 |
|---|---|
| SWR band | 最佳匹配（SWR / 回波损耗 / \|Z\|）以及 SWR < 2 的频带 |
| Resonances | 串联/并联谐振频率与电阻 |
| L/C match | L 型匹配网络两套拓扑的解 |
| Filter (S21) | 插入损耗、-3/-6/-60 dB 边沿、中心频率、Q、矩形系数 |
| Crystal (S21) | fs / fp / Rm / Lm / Cm / Cp / Q |
| Cable (S11) | 延迟、按速度因子换算的长度、损耗 |
| Series LC / Shunt LC (S21) | 串联/并联 LC 谐振参数 |

**极限测试（Limit test）**：选择被测迹线，设置上限线、下限线（一个点=水平线，多个点=折线掩模），
图表上以虚线显示，中间显示 **PASS** 或 **FAIL · n** 角标；设置随配置一起保存。

---

## 10. 校准（Calibrate）

![校准面板：端口 1 的 OPEN/SHORT/LOAD、ISOLATION/THRU、校准件定义、端口延伸与校准槽](images/panel5.png)

### 10.1 基本概念

- 校准是**分步暂存**的：每测一个校准件，状态行会记录（O/S/L/T/I 字母），最后点
  **Done (apply) / 完成（应用）** 才生效；**Discard/丢弃** 会回到进入校准前的状态。
- 校准槽按**设备系列**分开保存（nanoVNA / LiteVNA / LibreVNA 各一套），换设备不会串用。
- 任何界面使用校准数据（图表、Smith、导出、分析）。

### 10.2 单端口 SOL / SOLT（nanoVNA、LiteVNA，以及 LibreVNA 的端口 1/2 分组）

1. 把**开路件**接在被测端口，点 **Open**；
2. 换**短路件**，点 **Short**；
3. 换**匹配负载**，点 **Load**；
4. 需要测 S21 时，接**直通**，点 **Thru**（可选 Enhanced response 改善 S21）；
5. 点 **Done (apply)**。

> LibreVNA 的校准页把端口 1 与端口 2 的 SOL 分成两组（Port 1 / Port 2），
> 测某一端口时另一端口接匹配负载。

### 10.3 双端口 12 项 SOLT（LibreVNA）

1. **Port 1** 组：OPEN / SHORT / LOAD（端口 2 接负载）；
2. **Port 2** 组：OPEN / SHORT / LOAD（端口 1 接负载）；
3. **THRU**：直连两端口测量；
4. **ISOLATION（可选）**：两端都接负载，仅用于修正泄漏；
5. **Done (apply)**：求解 12 项误差模型并对 S11/S21/S12/S22 同时修正。

求解器会做健壮性检查：校准件数据含 NaN/Inf、THROUGH 与反射标准不在同一频率网格、
解出的误差项不合常理（|directivity| 或 |source match| > 1，通常是 OPEN/SHORT 接反或接错端口）、
THROUGH 几乎没有传输等情况都会给出**可操作的中文提示**，而不是静默接受一份坏校准。

### 10.4 电子校准（LibreCAL）

- 需要接入 **LibreCAL** 模块；没有模块时「Electronic calibration…」按钮置灰并提示。
- 流程：选择 LibreCAL 端口对应关系与**系数集**（如 FACTORY）→ 选择单端口或双端口 →
  软件自动切换模块内部继电器并逐件采集 → 求解校准（单端口用 SOL，双端口用 12 项）。
- 状态行会显示「正在读取端口 1 的 OPEN…」等进度；继电器每次切换都会**校验数据确实变化**，
  没稳定会重试，避免同一个校准件被采集两次。
- 采集使用**设备原始数据**（不叠加当前校准），否则解出来的误差项是错的。

### 10.5 端口延伸（Port extension）

每个端口可设置：延迟（秒）、端口延伸长度（米）、直流损耗、损耗、损耗参考频率；
也可以点 **Open / Short** 让软件在延伸末端测开路/短路，自动推算延迟。用于把校准面"推"到电缆末端。

### 10.6 校准槽（保存/恢复）

- **Save cal slot…**：给当前校准起名保存（保存在应用配置里，按设备系列区分）。
- **Load cal slot…**：恢复某个已保存的校准；**删除**按钮删除槽。
- 也可以**导出/导入**校准槽文件（JSON），用于备份或换机器。

### 10.7 设备自身校准

勾选 **Use device's own calibration / 使用设备自身的校准**：
- LiteVNA 用 `DATA_MODE 3`，nanoVNA（固件 ≥7.0.1）用掩码 `scan`，让**设备固件**返回已校准的数据；
- 勾选后**不再叠加** app 校准（避免校准两次），「应用校准」复选框会被禁用并给出说明；
- 设备不支持时该复选框不显示，或勾选后被拒绝并提示原因；
- 校准件采集、端口延伸、电子校准始终使用**原始数据**。

---

## 11. 设备页（Device）

![设备面板：端口、连接、模拟器、设备信息、电池/截图/时钟、中频带宽与诊断](images/panel0.png)

按设备能力显示以下内容：

| 行 | 适用设备 | 说明 |
|---|---|---|
| Port / Refresh / Connect | 全部 | 端口选择与连接 |
| 型号/固件/硬件/协议/序列号 | 全部 | 连上后显示 |
| 统计（记录数、校验错、上次扫描耗时） | 全部 | 链路健康度 |
| **Read battery** | nanoVNA / LiteVNA | 读电池电压 |
| **Screenshot** | nanoVNA / LiteVNA | 读取设备屏幕（异步，不会卡界面）；弹窗内可 **Save PNG** |
| **Set clock** | nanoVNA / LiteVNA | 把电脑时间写入设备 RTC |
| **IF averaging** | LiteVNA（模拟器） | 设备内部中频平均 |
| **IF bandwidth** | nanoVNA（固件菜单）/ LibreVNA（按设备上报，常见 100 Hz–50 kHz） | 中频带宽 |
| **Power** | nanoVNA（0–3/Auto）、LiteVNA（双段）、LibreVNA（dBm） | 输出功率 |
| **Channels** | LiteVNA | 通道模式 |
| **MCU 温度** | LibreVNA | 设备温度 |
| **Firmware update (DFU)…** | 未连接 / nanoVNA | 打开 DFU 升级窗口 |
| **LibreVNA firmware update…** | LibreVNA | 打开 `.vnafw` 升级窗口 |
| **Simulator / DUT / LibreVNA demo / 导入 .s1p/.s2p** | 未连接 / 模拟器 | **连上真机后自动隐藏** |
| **Comms monitor** | 全部（模拟器无意义） | 把每次串口收发以十六进制写进日志面板 |

---

## 12. 固件更新

> 升级时请勿断电、勿拔线。升级过程中设备会重启，属于正常现象。

### 12.1 nanoVNA（STM32 DFU）

1. 让设备进入 **DFU 模式**：断电，按住面板按键/拨杆再上电；或在串口终端发送 `dfu` 命令。
2. 设备页点 **Firmware update (DFU)…**（未连接时也可见）。
3. 在 **DFU device** 下拉框里选择设备（窗口每隔几秒自动重扫，也可以点 **Refresh**）。
4. **Browse…** 选择固件文件（`.dfu` / `.hex` / `.bin`）。
5. 点 **Upload/上传**。流程：擦除 → 写入 → 校验；进度条显示百分比与已用时间，
   每一步都有中文状态（擦除/写入/校验）。
6. **完成后设备会自动重启进入新固件**（窗口日志会写明是否确认重启）。
   如果设备仍停在 bootloader，点 **Restart device / 重启设备** 再试，或手动断电重启。

写入采用 2 KB 分块、**每个数据段只发一次地址命令**的顺序块号方案（每块两次控制传输而不是四次）。

### 12.2 LiteVNA（串口 bootloader）

LiteVNA 在连接时若检测到自己处于串口 bootloader（`fwMajor 0xff`），界面会提示并使用
**串口烧写窗口**完成升级；升级完成后设备自动重启进入新固件。

### 12.3 LibreVNA（`.vnafw`）

1. 连接 LibreVNA（或让它处于可识别状态）。
2. 设备页点 **LibreVNA firmware update…**。
3. 选择 `.vnafw` 镜像（含 FPGA 与 CPU 两段，带 CRC 校验）。
4. 开始写入：软件会校验镜像头、CRC、地址范围，再分段写入并显示进度。
5. 完成后设备自动重启；若提示**协议版本不匹配**，说明固件与本软件版本不匹配，
   按提示更新其中一方即可（不匹配时软件不驱动扫描，但允许刷固件）。

---

## 13. 文件（Files）：导出、导入、设置、语言

![文件面板：Touchstone 格式、文件名前缀、自动保存、导出与设置](images/panel6.png)

| 控件 | 说明 |
|---|---|
| **Touchstone format** | `Real/Imag`、`Mag/Angle`、`dB/Angle` 三种数据格式 |
| **File name prefix** | 导出文件名的前缀（默认 `ZeenkoVNA`） |
| **Save every sweep as Touchstone** | 自动保存：每次扫描写一个文件到指定文件夹 |
| **Auto-save folder…** | 选择自动保存目录 |
| **Save S1P / S2P / CSV** | 手动导出当前（**已校准**）数据；单端口设备写 `.s2p` 时 S12=S21、S22=0，界面有说明 |
| **Import .s1p/.s2p as reference…** | 作为参考曲线叠加（虚线） |
| **Export / Import settings…** | 导出/导入整套设置（JSON，含迹线、标记、校准槽索引等） |
| **Reset all settings** | 恢复出厂默认（按设备系列各自的默认值） |
| **Language** | 界面语言：English、中文、Español、Français、Português、Русский、日本語、한국어、Deutsch、Polski、Українська、Nederlands |

---

## 14. 内置模拟器

不需要任何硬件：

- 设备页点 **Simulator**，在下拉框选择被测件（天线、滤波器、晶体、电缆、RLC，或校准标准件），
  再点 **扫描**；
- **LibreVNA demo**：模拟一台真正的双端口 LibreVNA（按真实 USB 批量协议交互），
  可以完整走通 12 项校准与电子校准流程；
- **Import .s1p/.s2p (simulator)**：把实测文件当作模拟被测件回放（扫描范围会跟随文件）；
  注意这一步需要先断开真实设备。

命令行 `ZeenkoVNA.exe --sim --run` 可以直接以模拟器连续扫描方式启动，适合演示与截图。

---

## 15. 快捷键与鼠标操作

| 操作 | 说明 |
|---|---|
| `Ctrl+L` | 显示/隐藏日志面板 |
| `Esc` | 退出图表全屏 |
| 滚轮（图表） | 缩放/平移（按住 Shift 滚轮移动迹线） |
| 拖动 Y 轴刻度区 | 整体平移该迹线 |
| 双击图表 | 放置激活标记 |
| 拖动标记 | 移动标记（矩形图与 Smith 图都支持） |
| 右键图表 | 标记菜单 |
| 双击坐标轴 | 打开显示面板 |

---

## 16. 疑难排查

| 现象 | 原因与处理 |
|---|---|
| Port 列表里没有设备 | 检查 USB 线（部分线只供电）；nanoVNA/LiteVNA 需要 USB 串口驱动；LibreVNA 的 WinUSB 驱动 Windows 一般自带，若显示未知设备再装官方驱动；点 **Refresh** 重新枚举 |
| 连上但扫描无数据 | 检查频率范围是否落在设备能力内；看设备页统计里记录数是否增长；日志面板（`Ctrl+L`）看错误 |
| 曲线全是噪声 | 未接被测件、功率太低或中频带宽过宽；先用 SOL 校准并提高平均 |
| 校准后仍然不准 | 校准件接错端口/接反（OPEN/SHORT 交换会解出 \|Es\|>1 的非法解，软件会直接报错）；校准件定义与实际不符；扫描范围与校准范围差异过大（会插值，超出范围会外推） |
| 电子校准按钮置灰 | 未接入 LibreCAL，或当前设备不可扫描；接入后点端口 **Refresh** |
| 截图很慢或失败 | 设备把 `capture` 返回成了图片文件（设备菜单里改了截图格式）；按提示把设备截图格式改回未压缩格式 |
| 固件更新后设备仍在 DFU | 点 **Restart device**；仍不行则断电重启（见第 12 节） |
| 界面卡顿 | 关闭「连续扫描」或降低点数/平均次数；`ZEENKOVNA_LOG_TIMING=1` 可以看到绘制耗时 |
| LibreVNA 提示协议版本不匹配 | 固件与本软件版本不匹配：更新固件或更新软件 |

---

## 17. 附录

### 17.1 频段预设

160/80/60/40/30/20/17/15/12/10/6/4/2/1.25 m、70 cm、23 cm、13 cm（Wi-Fi 2.4）、9 cm、
LoRa/ISM 433、ISM 868、ISM 915、GPS L1、Wi-Fi 5、HF 1–30 MHz、Full range。

### 17.2 迹线格式

LOGMAG、SWR、PHASE、UNWRAPPED PHASE、DELAY、SMITH、POLAR、LINEAR、REAL、IMAG、
R（电阻）、X（电抗）、|Z|、Q、串联 C/L、并联 R/X/C/L、G（电导）、B（电纳）、|Y|、
Z 相位、回波损耗、失配损耗、增益。

### 17.3 术语

| 术语 | 含义 |
|---|---|
| SOL / SOLT | Short-Open-Load(-Thru) 校准 |
| 12 项误差模型 | 双端口校准：正反向的 Ed/Es/Er/El/Et/Ex |
| E-cal | 电子校准（用继电器切换标准件，如 LibreCAL） |
| 端口延伸 | 把校准参考面沿电缆延伸（延迟+损耗补偿） |
| 待机触发 | LibreVNA 协议 13+ 的逐轮触发扫描方式，比自由运行更干净 |

### 17.4 许可与声明

- 本软件以 **GPL-3.0-or-later** 发布；使用 **Qt 6**（LGPL-3）与 **QCustomPlot 2.1.1**（GPL）。
- 设备协议与算法移植自 DiSlord/NanoVNA-App 与 WebVNA；12 项校准求解器的部分代码来自 MIT 许可的实现。
- **Zeenko 对上述软件中提及的商标和专利保留专用权。**
- **Zeenko、LiteVNA、LibreVNA、LibreCAL 是 Zeenko 的商标；nanoVNA-H 与 nanoVNA-H4 是 Zeenko 开发的
  矢量网络分析仪。** 文中提到的其它产品名称属其各自所有者，仅用于说明兼容性，不表示任何隶属或授权关系。
- 完整许可条款见软件「关于」窗口与项目 `README.md`。

---

*本说明书随软件更新，若与界面不一致，以软件内提示为准。*
