# ZeenkoVNA User Guide

Applies to ZeenkoVNA 1.3.0 (Qt 6 / C++20 desktop build).

Supported hardware: nanoVNA-H / nanoVNA-H4, LiteVNA, **LibreVNA (two-port)**,
**LibreCAL (electronic-calibration module)**, built-in simulator

- PDF version of this guide: [USER-GUIDE-EN.pdf](USER-GUIDE-EN.pdf)
- 中文使用说明书: [USER-GUIDE-ZH.md](USER-GUIDE-ZH.md) (PDF: [USER-GUIDE-ZH.pdf](USER-GUIDE-ZH.pdf))
- Linux build/deploy guide: [LINUX.md](LINUX.md) (English: [LINUX-EN.md](LINUX-EN.md))
- Project overview and building: [../README.md](../README.md)

---

## Contents

1. [Overview](#overview)
2. [Supported hardware and capability matrix](#supported-hardware-and-capability-matrix)
3. [Installing and first start](#installing-and-first-start)
4. [Connecting a device](#connecting-a-device)
5. [Window overview](#window-overview)
6. [Stimulus: sweep settings](#stimulus-sweep-settings)
7. [Display: traces, scales, memory, TDR](#display-traces-scales-memory-tdr)
8. [Markers](#markers)
9. [Measure: analyses and limit test](#measure-analyses-and-limit-test)
10. [Calibrate](#calibrate)
11. [Device panel](#device-panel)
12. [Firmware update](#firmware-update)
13. [Files: export, import, settings, language](#files-export-import-settings-language)
14. [Built-in simulator](#built-in-simulator)
15. [Keyboard and mouse](#keyboard-and-mouse)
16. [Troubleshooting](#troubleshooting)
17. [Appendix](#appendix)

---

## 1. Overview

ZeenkoVNA is a desktop application for vector network analysers, written natively in Qt 6 / C++20
(no browser engine). The device protocols, calibration maths and analyses are ported from
DiSlord/NanoVNA-App and WebVNA.

What it gives you:

- Four device families from one program: nanoVNA-H/H4 (v1 text protocol), LiteVNA
  (binary protocol), **LibreVNA (USB bulk, a real two-port instrument measuring S11/S21/S12/S22)**
  and the **LibreCAL electronic-calibration module**.
- 37 trace formats, rectangular / Smith / overlay charts, up to 8 traces across 4 chart slots, each
  trace with its own scale.
- A complete calibration chain: one-port SOL/SOLT, **two-port 12-term SOLT**, **LibreCAL electronic
  calibration**, port extension, calibration slots per device identity, and the device's own
  calibration.
- Advanced processing: **TDR time gate** (frequency-domain round trip), **Two-Thru fixture
  de-embedding**, **matching-network embedding/de-embedding**, **reference-impedance
  renormalization**, **through normalization**, Peak Table and linked markers.
- Markers, measurements (SWR / resonances / L-network match / filter / crystal / cable / LC), a limit
  test, Touchstone and CSV export, and firmware updates (DFU / serial bootloader / `.vnafw`).
- A built-in simulator and a “LibreVNA demo”, so every workflow can be exercised without hardware.

---

## 2. Supported hardware and capability matrix

| Device | Link | Max points | Frequency | Device-specific features |
|---|---|---|---|---|
| nanoVNA-H | USB serial (`ch>` text protocol) | 101 | 10 kHz – 1.5 GHz (2 GHz by hand) | IF bandwidth from the firmware menu, power 0–3, `capture` screenshot, `time` clock, device-side calibration through the masked `scan` (fw ≥ 7.0.1), STM32 **DFU** update |
| nanoVNA-H4 | as above | 401 | as above | as above, 480 × 320 screen |
| LiteVNA | USB CDC (binary protocol) | 65535 | 10 kHz – 6.3 GHz | IF averaging, two-band power, channel mode, battery voltage, RTC register, `0xEE` screenshot, serial-bootloader update, device-side calibration (`DATA_MODE 3`) |
| **LibreVNA** | **USB bulk (WinUSB on Windows, libusb-1.0 on Linux/macOS, protocol 14)** | **4501** | **10 MHz – 6 GHz** | **two-port measurement of all four parameters; IF bandwidth (the device's own range, typically 100 Hz – 50 kHz); output power; MCU temperature; 12-term SOLT calibration; standby-triggered sweeps; `.vnafw` update** |
| **LibreCAL** | **USB CDC (SCPI)** | — | — | **electronic-calibration module: one-port (Open/Short/Load) and two-port (12-term) e-cal, reads its own coefficient sets (e.g. FACTORY)** |
| Built-in simulator | none | 201 | from the settings | synthetic DUTs, including a “LibreVNA demo” two-port device |

The UI follows the connected instrument: once real hardware is connected the simulator controls
disappear, a nanoVNA shows no LibreVNA power/temperature rows, a LibreVNA shows no battery, screen
capture or clock, and a device sitting in its bootloader only offers the firmware-update entry.

---

## 3. Installing and first start

### Windows (recommended)

1. Unpack `ZeenkoVNA-1.3.0-win64.7z` anywhere you have write access.
   Windows 11 opens 7z natively in File Explorer; older Windows needs [7-Zip](https://www.7-zip.org/).
2. Run `ZeenkoVNA.exe`. The first start creates the settings
   (`HKCU\Software\ZeenKo\ZeenkoVNA`).
3. A nanoVNA/LiteVNA installs its USB serial driver automatically. **The LibreVNA's WinUSB driver
   normally ships with Windows itself** (the device binds to it on its own), so nothing has to be
   installed; only if the Device Manager shows it as an unknown device do you need the driver that
   comes with the official LibreVNA package.

### Linux

See [LINUX.md](LINUX.md): install the Qt 6 dependencies, build, and copy
`packaging/linux/99-zeenkovna.rules` to `/etc/udev/rules.d/` (covers nanoVNA, LiteVNA, **LibreVNA**
and LibreCAL). Release assets also include an AppImage
(`ZeenkoVNA-<version>-x86_64.AppImage`): `chmod +x` and run, no installation needed, but the
udev rule above is still required.

### Command line and environment

| Option / variable | Effect |
|---|---|
| `--sim` | connect the built-in simulator and sweep once (`--sim --run` keeps sweeping) |
| `ZEENKOVNA_AUTOCONNECT=auto` | open the first recognised device at start-up |
| `ZEENKOVNA_PROFILE=<name>` | use a separate settings profile (testing) |
| `ZEENKOVNA_LOG_TIMING=1` | print per-sweep/paint timings to the console (diagnosing lag) |

---

## 4. Connecting a device

1. Open the **Device** panel (first button in the right-hand column).
2. The **Port** list contains:
   - `COMx (VNA)` — nanoVNA / LiteVNA serial ports;
   - `LibreVNA (USB) · serial` — LibreVNA devices;
   - other serial ports (normally not needed).
   LibreCAL ports are deliberately not listed (binary VNA commands would upset its SCPI parser).
3. Click **Connect**. Once connected:
   - the header shows the model and firmware (points/records too for a LibreVNA);
   - the Device panel shows model, firmware, hardware, protocol, serial number and link counters;
   - only the settings rows the instrument really has are visible.
4. Click **Disconnect** to close the link. Unplugging the cable falls back to “not connected”.

> **LibreVNA protocol mismatch:** if the device firmware speaks a different protocol version than
> this build, the app does not drive it (every stimulus command is versioned) but offers the firmware
> update window instead — see section 12.

---

## 5. Window overview

![The main window: header bar, rectangular chart, the panel buttons on the right, the marker table and the analysis panel below](images/main.png)


- The panel buttons (including the new **De-embedding** tab) behave like WebVNA's tabs: opening one closes the others and the active
  button stays highlighted. Each panel is a separate window you can move, float and resize.
- The header **calibration badge** opens the Calibrate panel. Its colour tells what the calibration
  means for the data on screen:
  - green — applied point for point;
  - yellow — interpolated / device calibration / not applied yet;
  - red — raw data, calibration switched off, or extrapolated outside the calibrated range.
- Each chart header has **PNG** (save the plot), **▣/❐** (fill the chart area / restore) and **⛶**
  (fullscreen, `Esc` leaves). Rectangular panes also carry the scale tools: trace picker,
  `−`/`+` (1-2-5 scale per division), `▲`/`▼` (move the trace) and **Auto**.

---

## 6. Stimulus: sweep settings

![Stimulus panel: start/stop, centre/span, points, mode, sweep averaging and the band presets](images/panel1.png)

| Control | Meaning |
|---|---|
| Mode | **Start/Stop**, **Center/Span**, **CW (zero span)** |
| Start/Stop, Center/Span, CW frequency | MHz; values outside the instrument's range are clamped |
| Points | limited by the device (H 101 / H4 401 / LiteVNA 65535 / LibreVNA 4501) |
| **Sweep averaging** | averages whole sweeps in software (1/2/4/8/16/32); works on every device, costs refresh rate |
| **Discard outliers** | when averaging, discard this many samples farthest from the per-point mean before averaging |
| **Display accumulation** | Off / Average / Exponential / Min hold / Max hold, with depth 2–256 and **Restart accumulation**; applied to the calibrated display data (completed sweeps only) |
| **Sweep** | one sweep |
| **Continuous** | continuous sweeps (the LibreVNA uses standby-triggered single passes) |
| **Band presets** | amateur bands (160 m … 23 cm), ISM/LoRa 433, 868, 915, GPS L1, Wi-Fi 2.4/5, HF 1–30 MHz, Full range |

Before a sweep the settings are validated: positive span, a frequency step that does not round to
0 Hz, a point count inside the device limit, and so on. Invalid values are reported instead of being
sent to the instrument.

**Segmented sweep**: tick the option in the Stimulus title bar to define up to nine bands, each with
its own start/stop and point count. A shared boundary between adjacent bands is measured once. Real
unswept gaps are compressed out of the X axis; the complete configured plan is always shown, segment
boundaries are drawn as vertical separators, and the tick label gives the frequencies on both sides
(e.g. `200 | 300`). Traces are broken across real gaps. Reference, memory and limit samples that fall
inside an unswept gap are filtered out instead of being clamped onto a segment edge. While the plan
has a gap, TDR and standard-capture calibration are disabled because both would interpolate
unmeasured bands; close the gaps or use a normal sweep first.

**Automatic splicing**: a normal linear, logarithmic or CW sweep that asks for more points than one
device transfer can carry is split into contiguous passes and joined into one complete trace. Partial
traces refresh as the passes arrive.

---

## 7. Display: traces, scales, memory, TDR

![Display panel: layout, the channel/format/chart/colour of all eight traces, scale, memory slots, reference files and TDR](images/panel2.png)

### 7.1 Layout and traces

- **Layout**: single, left-right, top-bottom, two-on-top-one-below, one-on-top-two-below,
  two-on-the-left-one-on-the-right, one-on-the-left-two-on-the-right, four charts (2×2).
- Up to 8 traces (TR1–TR8). Each trace selects:
  - **channel**: S11 / S21 (S12 / S22 on a two-port instrument);
  - **chart slot**: C1–C4 or off;
  - **format**: 37 formats (LOGMAG, SWR, PHASE, unwrapped phase, DELAY, SMITH, POLAR, LINEAR, REAL,
    IMAG, R, X, |Z|, Q, series/parallel L & C, G, B, |Y|, return loss, mismatch loss, gain, and
    transmission-series/shunt R, X, |Z|, L and C for S21/S12);
  - **smoothing**: boxcar width 1–51 sweep points on the complex data (1 = off);
  - **colour**, and either auto scale or **scale/div + reference + reference position** (per trace).
- A slot holding both rectangular and circular traces automatically becomes an **overlay** chart
  (the Smith grid is drawn on top of the rectangular plot).

### 7.2 Memory traces (A–D) and math

- **Store A/B/C/D** copies the active trace into that memory slot; **Clear** empties it.
- **TRn shows**: data / data + memory / memory only; **Normalize** and **Normalize peak** scale the
  trace (subtracting a memory trace shows the change).

### 7.3 Reference files

**Reference files → Import .s1p/.s2p…** overlays a measured file as a dashed reference curve.
To replay a file as actual trace data, use the simulator instead (section 14).

### 7.4 Time domain (TDR / DTF)

- Transform: low-pass impulse, low-pass step or band-pass, computed with a zero-padded FFT.
- Windows: rectangular, Kaiser 6, Kaiser 13, Hann, Hamming, Blackman and Blackman-Harris.
- The window's coherent gain is compensated, so non-rectangular windows do not attenuate impulse
  magnitudes or the largest-discontinuity read-out.
- **Zero padding** ×1/×2/×4/×8/×16 refines the time axis; **Extrapolate to DC** estimates the
  missing DC/low-band terms for low-pass transforms whose sweep does not start near 0 Hz.
- The X axis can be time or distance; set the **velocity factor** (or pick a common cable from the
  catalogue). A maximum distance of 0 means all.
- On a two-port instrument the **Channel** selector chooses S11 (port 1) or S22 (port 2) as the
  reflection parameter; the TDR markers, search and candidate-peak read-out follow it.
- The low-pass modes need a sweep that starts near 0 Hz with even spacing; the app warns otherwise.
- Transform size is bounded. If a high-start, narrow-span low-pass sweep exceeds the limit,
  widen the span or select band-pass mode.
- TDR is disabled while a custom segmented plan has gaps; it cannot meaningfully interpolate
  unmeasured bands.
- The panel shows **Resolution**, **Unambiguous range** and the **Largest candidate peak**.
  A candidate may be a window sidelobe or reference-plane leakage and needs independent
  verification. The periodic boundary guard is excluded from the candidate search; an echo
  in that ambiguous region remains on the plot.
- In TDR mode the marker table's second column becomes **distance** or **time**, and
  Search/Tracking operate on the transformed time-domain response. Markers are placed on the
  positive-time curve (band-pass and both low-pass modes).
- **TDR time gate** (a separate Display group): choose S11/S21/S12/S22, band-pass or band-stop,
  start/stop time (ns) and a rectangular/Hann/Hamming window. It changes the **frequency-domain
  data** through an FFT round trip, so charts, markers, analyses and exports all see the gated data.
  Time zero is the calibration/reference plane; negative delays wrap around the periodic FFT
  interval. A gate that excludes the main response also removes it from exports.

### 7.5 Misc

- **Logarithmic frequency axis** (also in the `View` menu).
- **Reference impedance** (De-embedding panel): 50 Ω by default; 75 Ω or another value changes the
  display/analysis/export reference while calibration keeps its internal 50 Ω basis. A Touchstone
  file with any positive reference impedance is converted to the internal 50 Ω basis first and then
  to the current display value; exported headers use the current reference impedance.
- The small `C1…C4` chip in a chart's corner is its slot number.

---

## 8. Markers

![Markers panel: M1–M8, frequency, tracking, search and the marker operations](images/panel3.png)

- Up to 8 markers (M1–M8). On the curves a marker is a **downward triangle** whose tip touches the
  trace, coloured like that trace; the active marker is filled, the others are outlined.
- **Frequency**: type a number in MHz, or use a `kHz` / `MHz` / `GHz` suffix.
- **Step**: `◀ ▶` move the active marker by one sweep point; dragging works too.
- **Tracking**: off / max / min / peak left/right / valley left/right / −N dB lower/upper /
  resonance (X = 0) / peak next / target left/right, re-searched after every sweep. The −N dB
  modes use the **BW level** field (default 3 dB) and are intended for dB or SWR traces; resonance
  uses the trace's reactance crossing; peak next finds the next lower local maximum; target
  searches find crossings of the **Target** value.
- **Search**: Max / Min / Peak left / Peak right / Valley left / Valley right / −N dB lower/upper /
  Resonance (X = 0) / Peak next / Target left/right.
- **Δ ref**: with a reference marker set, the other markers show differences.
- **Link**: put markers into Group A–D; enabled markers in the same group move to the same
  frequency together.
- **Peak Table…**: lists local maxima of the current Search on trace above a threshold (up to 256),
  sorted by value; double-click a row to place the active marker there. Peak Table works on the
  frequency-domain trace values; TDR's largest candidate peak remains in the Display TDR read-out.
- **Marker details**: the card in the Markers panel shows all derived values for the active marker
  (magnitude, return loss, VSWR, R+jX, |Z|, Q, series/parallel L and C, admittance, and for S21/S12
  the series/shunt impedance and L/C). A channel selector chooses S11/S21/S12/S22, defaulting to the
  marker's Search on trace. With Δ ref enabled, each row shows both its value and the difference
  from that reference marker (same channel); in TDR mode the card shows distance, time and the
  displayed TDR response.
- **Operations**: `→ Start`, `→ Stop`, `→ Centre`, `→ Span`, `→ E-delay` write the marker frequency
  back into the sweep settings, or add the group delay of the marker's trace to that channel's
  electrical delay (S11/S21/S12/S22); **Zoom markers** sets the sweep start/stop to the range
  between the enabled markers.
- **All off** clears every marker.
- The **marker table** below the charts has one column per enabled trace; clicking a row makes that
  marker active.

### Mouse gestures (rectangular and Smith charts)

| Action | Effect |
|---|---|
| Click a marker triangle | select it (it becomes the active marker) |
| Drag a marker | move the active marker to the nearest sweep point |
| Double-click the chart | place the active marker at the nearest sweep point |
| Right-click the chart | marker menu (add/delete markers) |
| Hover a rectangular chart | crosshair read-out |

---

## 9. Measure: analyses and limit test

![Measure panel: the analysis modes and the limit test](images/panel4.png)

On a two-port instrument the **Direction** selector switches the analyses between **Forward (S11/S21)**
and **Reverse (S22/S12)**: reflection analyses then use port 2's S22 and transmission analyses use
the reverse S12. TDR has its own S11/S22 channel selector.

**Analysis modes** (recomputed after every sweep, shown in the analysis panel):

| Mode | Output |
|---|---|
| SWR band | antenna summary: resonance (X=0), Z at resonance, minimum SWR, return loss, SWR band, loaded Q and a tuning hint; the SWR threshold is adjustable |
| Resonances | series/parallel resonance frequencies with resistance |
| L/C match | both L-network topologies with loaded Q, fractional bandwidth, residual SWR and a quarter-wave transformer suggestion when the load is nearly real |
| Filter (S21/S12) | all four topologies: band-pass, band-stop, low-pass and high-pass; insertion loss, -3/-6/-10/-20/-60 dB cutoffs, centre/notch, Q, shape factor, pass-band ripple, stop-band rejection and dB/octave + dB/decade roll-off. Choose the topology explicitly or leave **Automatic**; **Place markers** sets M1–M3 to the centre and cutoffs, and **Auto markers** does it after every sweep |
| Crystal (S21/S12) | fs / fp / Rm / Lm / Cm / Cp / Q |
| Cable (S11/S22) | delay, length, loss, implied VF from a known length, selected cable, catalogue loss and nominal impedance |
| Series LC / Shunt LC (S21/S12) | resonator parameters |

The Measure panel also offers a **Cable** preset (RG-58, RG-213, RG-316, LMR-240/400/600,
RG-6, etc. — selecting one fills the velocity factor) and a **Known length** field; **Use VF from
length** derives the velocity factor from the measured delay.

The analyses that use impedance, matching networks or crystal parameters use the current
**Reference impedance** (De-embedding panel, 50 Ω by default). SWR and transmission-loss
quantities are ratio-based and are not affected.

**Limit test**: pick a trace, enter upper and lower limit points (one point is a flat line, several
make a sloped mask). The lines are drawn dashed with a **PASS** / **FAIL · n** badge and the
signed **Worst margin** (positive = smallest remaining margin, negative = largest violation); the
mask is saved with the settings.

---

## 10. Calibrate

![Calibrate panel: OPEN/SHORT/LOAD on port 1, ISOLATION/THRU, the cal-kit definition, port extension and the calibration slots](images/panel5.png)

### 10.1 Basics

- Calibration is **staged**: each measured standard is recorded (status letters O/S/L/T/I) and only
  **Done (apply)** makes it active; **Discard** restores the state from before the calibration.
- Active calibrations and slots are isolated by device family and serial number; simulators have
  their own separate identities. Calibration is not persisted for devices without a serial number.
  Legacy family-only data is retained but is not applied automatically; recalibrate the device.
  The current nanoVNA text-protocol driver does not read a serial number: its active calibration
  is session-only and named slots are unavailable. Use **Export file / Import file** to back up
  and restore a calibration explicitly, after verifying that it belongs to the current device.
- Every view that shows data uses the calibration (charts, Smith chart, exports, analyses).
- Standard capture is refused while a custom segmented plan has gaps. Close the gaps, or calibrate
  first with a normal sweep; a calibration captured on a full sweep still applies to segmented data.
- While a standard is being captured the Calibrate panel shows an indeterminate **Measuring …**
  bar with the standard name (and the number of passed sweeps). It stays visible for all
  software-averaged passes, so the button press is acknowledged even on a slow sweep.
- The LOAD residual is a back-substitution against a standard used to solve the calibration. It
  indicates fit consistency, not independent validation or a measured directivity specification.

### 10.2 One-port SOL / SOLT (nanoVNA, LiteVNA, and each LibreVNA port group)

1. Connect the **open** standard to the measured port, click **Open**.
2. Connect the **short**, click **Short**.
3. Connect the **load**, click **Load**.
4. For S21 connect a **through** and click **Thru** (Enhanced response improves one-port S21).
5. Click **Done (apply)**.

> On a LibreVNA the Calibrate panel splits into Port 1 and Port 2 groups; terminate the other port
> with a load while measuring one of them.

### 10.3 Two-port 12-term SOLT (LibreVNA)

1. **Port 1** group: OPEN / SHORT / LOAD (port 2 terminated).
2. **Port 2** group: OPEN / SHORT / LOAD (port 1 terminated).
3. **THRU**: connect the two ports directly and measure.
4. **ISOLATION (optional)**: both ports terminated, corrects leakage only.
5. **Done (apply)**: solves the 12-term error model and corrects S11/S21/S12/S22 together.

The solver validates its input: non-finite standard data, a THROUGH measured on a different
frequency grid, physically implausible solved terms (|directivity| or |source match| above 1 —
usually swapped OPEN/SHORT or the wrong port) and a THROUGH without usable transmission all produce
an actionable message instead of a silently accepted bad calibration.

### 10.4 Electronic calibration (LibreCAL)

- Requires a **LibreCAL** module; without one the “Electronic calibration…” button is disabled and
  says why.
- Flow: choose the LibreCAL port mapping and **coefficient set** (e.g. FACTORY), pick one-port or
  two-port, and the app switches the module's relays, captures each standard and solves the
  calibration (SOL for one port, 12-term for two).
- The status line shows “Reading P1 OPEN…” style progress. Every relay switch is verified (the trace
  must change), with retries, so a stuck relay cannot silently capture the same standard twice.
- The capture always uses the **device's raw data** — solving against already-calibrated data would
  produce wrong error terms.

### 10.5 Port extension

Per port: delay (s), extension length (m), DC loss (dB), loss (dB) and the loss reference frequency.
**Open / Short** buttons measure a standard at the far end of the extension and derive the delay.
**Auto delay** sets the active trace's port-extension delay from its phase slope (using the active
marker when enabled, otherwise the whole sweep). Use it to move the calibration plane to the end of
a cable.

### 10.6 Advanced de-embedding, reference impedance and through normalization

These stages live in the **De-embedding** panel. Their order is: calibration → through
normalization → port extension → Two-Thru → matching network → reference-impedance
renormalization → time gate. Calibration and port extension still use the internal 50 Ω basis.

- **Two-Thru fixture de-embedding**: calibrate at the fixture reference plane, connect the two
  fixture halves together (2xThru) and click **Measure 2xThru** to capture the calibrated data,
  then enable the option. The software assumes identical, reciprocal fixture halves, extracts a
  half network with the ABCD square root of the 2xThru measurement and applies `H⁻¹ M H⁻¹`.
  The fixture capture is session data: capture it again after a restart or settings import.
  Frequencies outside the captured fixture range are rejected and the correction is skipped for
  that sweep. The capture uses calibration-only data and excludes port extension; set port
  extension to zero before capturing 2xThru (or otherwise make the capture plane match the
  application plane).
- **Matching network**: add a cascade of series/shunt R, L and C at Port 1 or Port 2 and choose
  **Embed** or **De-embed**. Two-port cascades are supported; a one-port dataset only supports the
  Port 1 reflection correction. The UI units are Ω, nH and pF.
- **Reference impedance**: changes the display/analysis reference. Stored Memory traces are
  renormalized too, so they keep representing the same physical device.
- **Through normalization**: divides S21 and S12 by an already-calibrated through measurement
  (S11/S22 are unchanged). Data must lie within the captured through range and the through
  S21/S12 must be non-zero. Unlike 12-term SOLT it only corrects the transmission ratio and does
  not replace a full calibration.

Two-Thru and through-normalization capture frames are not restored on every start; settings
files save the matching-network parameters and enable flags, but the fixture/through frames must
be captured again and their switches reset when settings are loaded.
Touchstone replay and reference curves are treated as finished measurements: current
Two-Thru/matching-network/through corrections are not applied to them, while reference impedance
and display still follow the current settings.

### 10.7 Calibration slots

- **Save cal slot…** names and stores the current calibration under the current device identity.
- **Load cal slot…** restores one; the delete button removes it.
- Slots can also be **exported/imported** as JSON for backup or for another machine.

### 10.8 The device's own calibration

Enable **Use device's own calibration**:
- LiteVNA uses `DATA_MODE 3`; a nanoVNA (firmware ≥ 7.0.1) uses the masked `scan` command, so the
  **device firmware** returns already-calibrated data;
- the app's calibration is then **not** stacked on top (that would calibrate twice) and the
  “Apply calibration” checkbox is disabled with an explanation;
- the checkbox is hidden for devices that cannot do it, or refused with a reason;
- standard capture, port extension and electronic calibration always use **raw** data.

---

## 11. Device panel

![Device panel: port, connect, simulator, device information, battery/screenshot/clock, IF bandwidth and diagnostics](images/panel0.png)

Rows appear only for the connected instrument:

| Row | Devices | Notes |
|---|---|---|
| Port / Refresh / Connect | all | port selection and connection |
| Model / firmware / hardware / protocol / serial | all | shown once connected |
| Statistics (records, bad checksums, last sweep) | all | link health |
| **Read battery** | nanoVNA / LiteVNA | battery voltage |
| **Screenshot** | nanoVNA / LiteVNA | captures the device screen asynchronously (never blocks the UI); **Save PNG** in the dialog |
| **Set clock** | nanoVNA / LiteVNA | writes the PC time into the device RTC |
| **IF averaging** | LiteVNA (and the simulator) | device-side averaging register |
| **IF bandwidth** | nanoVNA (firmware menu) / LibreVNA (its own range, typically 100 Hz – 50 kHz) | |
| **Power** | nanoVNA (0–3/Auto), LiteVNA (two bands), LibreVNA (dBm) | |
| **Channels** | LiteVNA | channel mode |
| **MCU temperature** | LibreVNA | device temperature |
| **Firmware update (DFU)…** | disconnected / nanoVNA | opens the DFU window |
| **LibreVNA firmware update…** | LibreVNA | opens the `.vnafw` window |
| **Simulator / DUT / LibreVNA demo / import .s1p/.s2p** | disconnected / simulator | **hidden while real hardware is connected** |
| **Comms monitor** | all (pointless for the simulator) | hex-dumps every serial transfer into the log |

---

## 12. Firmware update

> Do not unplug or power off during an update. The device reboots when the update finishes — that is
> expected.

### 12.1 nanoVNA (STM32 DFU)

1. Put the device into **DFU mode**: power off, hold the jog/button while powering on, or send the
   `reset dfu` command over the serial console (firmware 1.2.52 or newer).
2. Click **Firmware update (DFU)…** in the Device panel (visible while disconnected too).
3. Choose the device in the **DFU device** list (the window rescans every few seconds, or click
   **Refresh**). The active Windows driver is shown in parentheses: WinUSB, libusb-win32, libusbK
   and ST's STTub30 are supported.
4. **Browse…** to the firmware file (`.dfu` / `.hex` / `.bin`).
5. Click **Upload**. The sequence is erase → write → verify, with a percentage and elapsed time plus
   a readable step line.
6. **The device restarts into the new firmware when the update is done** (the log says whether the
   restart was confirmed). If it stays in the bootloader, click **Restart device** or power-cycle it.

Writes use 2 KB blocks with one address command per segment (sequential block numbers), so a
chunk costs two control transfers instead of four.

### 12.2 LiteVNA (serial bootloader)

If a LiteVNA is found running its serial bootloader (`fwMajor 0xff`), the app says so and flashes it
through the serial-bootloader window; the device restarts into the new firmware afterwards.

### 12.3 LibreVNA (`.vnafw`)

1. Connect the LibreVNA (or make it recognisable).
2. Click **LibreVNA firmware update…** in the Device panel.
3. Pick the `.vnafw` image (FPGA + CPU sections, CRC protected).
4. The app validates the header, CRC and address ranges, then writes the sections with progress.
5. The device restarts when done. A **protocol mismatch** message means the firmware and this build
   disagree — update one of them (the app never drives a mismatched device, but it can still flash it).

---

## 13. Files: export, import, settings, language

![Files panel: Touchstone format, file-name prefix, auto-save, exports and settings](images/panel6.png)

| Control | Meaning |
|---|---|
| **Touchstone format** | `Real/Imag`, `Mag/Angle` or `dB/Angle` |
| **File name prefix** | prefix of exported file names (default `ZeenkoVNA`) |
| **Save every sweep as Touchstone** | auto-save: one file per sweep into the chosen folder |
| Auto-save format | S2P when S21 is available; unmeasured reverse parameters are labeled placeholders |
| **Auto-save folder…** | choose that folder |
| **Save S1P / S2P / CSV** | manual export of the current, **calibrated** data; a one-direction instrument writes `.s2p` with S12 = S21 and S22 = 0 (the panel says so) |
| **Import .s1p/.s2p as reference…** | overlay as a dashed reference curve; unordered frequencies are sorted, Touchstone files with a non-50 Ω reference are converted to the internal 50 Ω basis, and malformed rows/non-S parameters are rejected with a clear error |
| **Export / Import settings…** | whole settings set as JSON (traces, markers, calibration slot index, …) |
| **Reset all settings** | back to the per-family factory defaults |
| **Language** | English, 中文, Español, Français, Português, Русский, 日本語, 한국어, Deutsch, Polski, Українська, Nederlands |

---

## 14. Built-in simulator

No hardware needed:

- In the Device panel click **Simulator**, pick a DUT (antenna, filter, crystal, cable, RLC, or a
  calibration standard) and click **Sweep**.
- **LibreVNA demo** simulates a real two-port LibreVNA over the actual USB bulk protocol, so the
  12-term and electronic-calibration flows can be run end to end.
- **Import .s1p/.s2p (simulator)** replays a measured file as the DUT (the sweep range and native
  point count follow the file). Files with more than 1,001 points are replayed verbatim (up to
  65,535 points) instead of being interpolated down to the simulator's default 1,001-point
  ceiling. Disconnect real hardware first. Replay is treated as a finished measurement: the
  current calibration, Two-Thru, matching-network and through correctors are not applied;
  reference impedance and display still follow the current settings.

`ZeenkoVNA.exe --sim --run` starts straight into a continuously sweeping simulator, handy for demos
and screenshots.

---

## 15. Keyboard and mouse

| Action | Effect |
|---|---|
| `Ctrl+L` | show/hide the log panel |
| `Esc` | leave chart fullscreen |
| Wheel over a chart | zoom/pan (Shift+wheel moves the trace) |
| Drag in the Y-axis gutter | move that trace vertically |
| Double-click a chart | place the active marker |
| Drag a marker | move it (rectangular **and** Smith charts) |
| Right-click a chart | marker menu |
| Double-click an axis | open the Display panel |

---

## 16. Troubleshooting

| Symptom | Cause / fix |
|---|---|
| No device in the Port list | check the USB cable (some only charge); nanoVNA/LiteVNA need the USB serial driver, the LibreVNA's WinUSB driver normally ships with Windows (install the official one only if the Device Manager shows an unknown device); click **Refresh** |
| Connected but no data | check the frequency range against the device limits; watch the record counter in the Device panel; open the log (`Ctrl+L`) |
| Trace is all noise | nothing connected, power too low or IF bandwidth too wide; calibrate and increase averaging |
| Still inaccurate after calibration | standards on the wrong port or swapped (a swapped OPEN/SHORT solves to \|Es\| > 1 and is rejected); cal-kit definition wrong; sweep far outside the calibrated range (interpolated, and extrapolated beyond it) |
| Electronic calibration button disabled | no LibreCAL connected, or the device cannot sweep; connect the module and click **Refresh** |
| Screenshot slow or failing | the device answered with a picture file instead of pixels (its own screenshot format); follow the on-screen hint and switch it back |
| Device still in DFU after an update | click **Restart device**, otherwise power-cycle it (section 12) |
| UI feels slow | turn off continuous sweep, or lower points/averaging; `ZEENKOVNA_LOG_TIMING=1` shows the paint cost |
| LibreVNA protocol mismatch | firmware and app disagree — update the firmware or the app |

---

## 17. Appendix

### 17.1 Band presets

160/80/60/40/30/20/17/15/12/10/6/4/2/1.25 m, 70 cm, 23 cm, 13 cm (Wi-Fi 2.4), 9 cm,
LoRa/ISM 433, ISM 868, ISM 915, GPS L1, Wi-Fi 5, HF 1–30 MHz, Full range.

### 17.2 Trace formats

LOGMAG, SWR, PHASE, unwrapped phase, DELAY, SMITH, POLAR, LINEAR, REAL, IMAG, R (resistance),
X (reactance), |Z|, Q, series C/L, parallel R/X/C/L, G (conductance), B (susceptance), |Y|,
Z phase, return loss, mismatch loss, gain.

### 17.3 Terms

| Term | Meaning |
|---|---|
| SOL / SOLT | Short-Open-Load(-Thru) calibration |
| 12-term error model | two-port calibration: forward and reverse Ed/Es/Er/El/Et/Ex |
| E-cal | electronic calibration (relay-switched standards, e.g. LibreCAL) |
| Port extension | moves the calibration plane along a cable (delay + loss compensation) |
| Standby trigger | LibreVNA protocol 13+ way of triggering one sweep at a time (cleaner than free-running) |

### 17.4 License and notices

- This software is released under **GPL-3.0-or-later** and uses **Qt 6** (LGPL-3) and
  **QCustomPlot 2.1.1** (GPL).
- Device protocols and algorithms are ported from DiSlord/NanoVNA-App and WebVNA; parts of the
  12-term calibration solver come from an MIT-licensed implementation.
- **Zeenko reserves all rights to the trademarks and patents mentioned in this software.**
- **Zeenko, LiteVNA, LibreVNA and LibreCAL are trademarks of Zeenko; nanoVNA-H and nanoVNA-H4 are
  vector network analysers developed by Zeenko.** Other product names mentioned in this guide are
  the trademarks or product names of their respective owners and are used only to describe
  compatibility; no affiliation or endorsement is implied.
- The full license texts are in the application's **About** window and the project `README.md`.

---

*This guide is updated with the software; where it disagrees with the UI, the on-screen text wins.*
