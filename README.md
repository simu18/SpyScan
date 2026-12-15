# SpyScan — Handheld Multi-Sensor TSCM Device

**SpyScan** is a standalone handheld **Technical Surveillance Countermeasures (TSCM)** instrument built on a dual **ESP32-S3** architecture. It detects hidden spy cameras, covert audio transmitters, unauthorized Bluetooth LE trackers, rogue Wi-Fi access points, and Sub-GHz RF emitters without requiring a laptop.

**Team / Project:** **Cat Eye** · **Developer:** Rahaman Md Afifur (ITMO University, P3330) · **Course:** Embedded Systems

---

## Why SpyScan?

Conventional low-cost "bug detectors" only react when a device happens to be actively transmitting RF energy — missing cameras that are powered off, recording locally to SD cards, sitting idle on keep-alive, or operating outside standard Wi-Fi bands.

SpyScan solves this by fusing **five independent physical sensing channels** (optical retro-reflection, near-infrared, 2.4 GHz Wi-Fi traffic/CSI, Bluetooth LE, and 433 MHz Sub-GHz RF) into one handheld instrument with cross-layer verification and tamper-evident microSD logging.

---

## TSCM Capabilities

### 1. Covert Camera Detection (Core Layer)

| Capability | HUD Mode | How It Works |
|---|---|---|
| **Multi-Layer Fusion** | `AUTO FINDER` | Fuses optical, IR, Wi-Fi, BLE, and Sub-GHz cues into a single live `CONFIDENCE %` verdict |
| **Cat's-Eye Retro-Reflection** | `LENS FINDER` | Differential imaging (`LED ON − LED OFF`) via an on-axis 6-LED ring cancels ambient lighting; an off-axis LED pair separates real camera optics from ordinary metallic/glass glints (`σ ≈ 0.13` after frame averaging) |
| **Optical Ranging** | `OPTICAL RNG` | Estimates centimeter-scale distance to a retro-reflective lens candidate |
| **Near-Infrared Night-Vision** | `IR HUNTER` | Detects invisible `850–940 nm` IR illuminators using the OV3660 CMOS NIR response plus a dedicated 38 kHz / IR receiver (`GPIO 3`) |
| **Flash-Stimulus Correlation** | `FLASH STIM` | Pulses the optical LED ring while monitoring 2.4 GHz Wi-Fi uplink throughput; a sudden I-frame bitrate surge (`+2.67×`, `p = 0.0307`) proves **`LENS = WIFI STREAM`** |

### 2. Full-Room TSCM Suite (Beyond Spy Cameras)

| Capability | HUD Mode | What It Audits |
|---|---|---|
| **Live Room Census** | `THE ROOM` | Real-time `4×` counter showing active **DEVICES**, **TRACKERS**, **HIDDEN** SSIDs, and **CAMERAS** on one screen |
| **433 MHz Spectrum Waterfall** | `SPECTRUM` | Live `240×220` scrolling 20-bin RSSI waterfall (`433.0–434.9 MHz`) driven by the `SX1278` Sub-GHz radio on `SPI2` |
| **Sub-GHz Carrier & OOK Monitor** | `SUB-GHz` | Sweeps the `433.92 MHz` ISM band for analog audio bugs, wireless triggers, and OOK telemetry |
| **BLE Tracker Hunting** | `BLE SNIFFER` | Passively fingerprints Apple AirTag / Find My, Samsung SmartTag, and Tile beacons with RSSI centimeter distance tracking |
| **Wi-Fi Target Radar** | `WIFI RADAR` | Ranks 2.4 GHz access points and streaming clients by signal strength and packet-size / burst-interval behavior |
| **Through-Wall Motion & Vitals** | `CSI VITALS` | Analyzes Wi-Fi Channel State Information (CSI) variance to track room motion and breathing rate (`BPM`) |
| **Rogue AP & Flood Detection** | `HOSTILE RF` | Computes a `0–100` threat score for beacon floods, spoofed SSIDs, Evil Twins, and KARMA probes |
| **Forensic Export & Self-Test** | `EVIDENCE` / `DIAGNOSTICS` | Writes a `SHA-256` hash-chained and `SHA-512` signed JSON bundle to dedicated `SPI3` microSD (`sd=1`); runs a `7/7` subsystem self-test |

---

## V2 Dual-Processor Hardware Architecture

```text
+-----------------------------------+            +-----------------------------------+
|  Board 1: ESP32-S3-N16R8 (Main)   |            |  Board 2: ESP32-S3-N8R2 (Coproc)  |
|-----------------------------------|            |-----------------------------------|
| - OV3660 Camera (QVGA + NIR)      |   UART1    | - 2.4 GHz Wi-Fi Promiscuous / CSI |
| - 6 On-Axis + 2 Off-Axis LED Ring | <========> | - Bluetooth LE Extended Scanner   |
| - 2.4" ILI9341 240x320 Portrait   |  43 <-> 44 | - SX1278 433 MHz Radio (SPI2)     |
| - 3 Thumb Buttons (UP/SEL/BACK)   |            | - microSD Storage (SPI3 @ 4 MHz)  |
| - IR Receiver (GPIO 3 via divider)|            +-----------------------------------+
| - Li-Po + IP5306 + ADC1_CH0 VBAT  |
+-----------------------------------+
```

- **Full Pinout & Power Spec:** [`hardware/WIRING-V2.md`](hardware/WIRING-V2.md)
- **3D-Printed Enclosure (Bambu Lab STL / OpenSCAD):** [`hardware/3D_PRINTING_GUIDE.md`](hardware/3D_PRINTING_GUIDE.md)
- **Slide Deck (22-slide HTML presentation):** [`presentationspy.html`](presentationspy.html)

---

## Measured Validation Results

Benchmarked against real commercial Wi-Fi spy cameras and hardware subsystems:

- **Wi-Fi Stream Classifier:** `9 / 9` watched runs flagged the streaming camera with `0` false flags (`83%` large video frames vs. `100%` small control frames on normal devices).
- **Frame Clock Recovery:** `25 fps` camera frame rate extracted directly from Wi-Fi burst inter-arrival timing.
- **Optical Pipeline Noise Floor:** `σ ≈ 0.13` after multi-frame differential averaging.
- **Cross-Layer Flash Stimulus Proof:** `+2.67×` encoder bitrate surge at `50 ms` latency (`p = 0.0307`, 500-iteration permutation test).
- **Hardware Self-Test:** `7 / 7` subsystems passing (`sd=1` verified on dedicated `SPI3` microSD; `SX1278` Sub-GHz `PASS`).

---

## Build, Flash & Test

Requires **ESP-IDF 5.3+ / 6.x** (`idf.py`) for firmware and GCC/Python 3 for host unit tests.

```bash
# 1. Build and flash Board 1 (UI / Optical / Fusion Core)
idf.py -C firmware/bringup -p <MAIN_PORT> build flash

# 2. Build and flash Board 2 (RF Coprocessor + SX1278 + microSD)
idf.py -C firmware/coproc -p <COPROC_PORT> build flash

# 3. Run PC unit tests for hardware-independent C and Python modules
sh sim/test/run_tests.sh
```

For automated two-board loopback verification (`M01`–`M52`), see [`hardware/LOOPBACK.md`](hardware/LOOPBACK.md).

---

## Repository Layout

```text
SpyScan/
├── firmware/
│   ├── common/          # Shared UART record protocol (spyscan_proto.h) & pin maps
│   ├── bringup/         # Board 1 ESP-IDF firmware (OV3660, optical, IR, ILI9341 HUD)
│   ├── coproc/          # Board 2 ESP-IDF firmware (Wi-Fi/CSI, BLE, SX1278, SPI3 microSD)
│   └── peer/            # Loopback test peer firmware for automated hardware CI
├── hardware/            # V2 wiring spec (WIRING-V2.md), loopback guide, OpenSCAD & STL files
├── docs/
│   ├── tz/              # Technical specification (TZ_SpyScan_v2.md)
│   ├── architecture/    # System architecture docs, PlantUML diagrams & PNG/SVG exports
│   ├── plan/            # Project stage plan
│   └── journal/         # Engineering progress log
├── experiments/         # Experimental protocols, raw captures & analysis scripts (E1–E3)
├── tools/               # Python capture, flash-stimulus, IR, BLE, Sub-GHz & correlation scripts
├── sim/
│   ├── test/            # PC C & Python unit tests (run_tests.sh)
│   └── wokwi/           # Browser-based ESP32-S3 + ILI9341 Wokwi HMI simulation
├── presentationspy.html # Standalone 22-slide project presentation
└── README.md
```

---

## Responsible Use

SpyScan is developed for **defensive Technical Surveillance Countermeasures (TSCM)** research, authorized room/privacy audits, and embedded systems coursework at ITMO University. Use only in environments and on hardware you own or are explicitly authorized to inspect.
