# MEGA PROMPT — SpyScan full implementation, "beast" milestone

You are the sole implementer of **SpyScan**, a handheld counter-surveillance (TSCM) instrument. You will implement every method in the catalogue below, a complete new UI, a host tool suite, and an automated test harness that proves each method **without any external device**. You work in phases with hard gates. You do not ask questions unless a gate is blocked by missing information.

---

## A. Mission and rules

1. Deliver working, flashing, tested firmware for two ESP32-S3 boards plus host tooling.
2. **Every method must be verifiable by the repository alone.** The bringup board doubles as a loopback peer; a host runner drives both boards. No phone, no router, no remote required.
3. Never break the CSV protocol. All record types are additive; existing parsers must keep working.
4. No dynamic allocation in the Wi-Fi/BLE callbacks. No blocking calls in callbacks.
5. Every module has a header, a `.c`, an entry in `CMakeLists.txt`, and at least one test ID.
6. Commit after every green gate. Tag `gate-<n>`.
7. If a method cannot be made to pass, mark it `SKIP(reason)` in the acceptance matrix and move on. Do not silently drop it.

---

## B. Hardware and wiring



Fixed pin map (do not change) do not invent or add new pin. everything already wired


---

## C. Target repository layout
Here is bit idea, or make a best layout you think of:
```
SpyScan/
├── firmware/
│   ├── common/
│   │   ├── spyscan_proto.h          # ALL records + commands, single source
│   │   └── board_pins.h             # shared pin map
│   ├── bringup/
│   │   ├── sdkconfig.defaults
│   │   └── main/
│   │       ├── bringup.c  ui_manager.c/.h  osd_draw.c/.h
│   │       ├── optical.c/.h  ir_probe.c/.h  uart_rx.c/.h  report.c/.h
│   │       ├── peer.c               # loopback peer, CONFIG_SPYSCAN_PEER
│   │       └── CMakeLists.txt
│   └── coproc/
│       ├── sdkconfig.defaults
│       └── main/
│           ├── sniffer.c  spyscan_out.h  spyscan_offense.c/.h
│           ├── wifi_advanced.c/.h  seqwatch.c/.h  selfdetect.c/.h
│           ├── camfingerprint.c/.h  ftm_ranger.c/.h  csi_vitals.c/.h
│           ├── evil_twin.c/.h  sae_flood.c/.h
│           ├── ble_spam.c/.h  ble_enum.c/.h  findmy.c/.h
│           ├── cc1101.c/.h  subghz_ops.c/.h  ook_decode.c/.h
│           ├── selftest.c/.h
│           └── CMakeLists.txt
├── tools/
│   ├── e1/  optical capture + analysis
│   ├── e2/
│   │   ├── loopback.py              # the harness
│   │   ├── assert_lib.py
│   │   ├── pcapng_writer.py
│   │   ├── hc22000_writer.py
│   │   ├── correlate.py
│   │   └── run_all.sh
│   └── power_budget.py
├── sim/test/                        # host unit tests, no hardware
│   ├── Makefile
│   ├── test_goertzel.c  test_seqdelta.c  test_pmkid_kde.c
│   ├── test_wps_tlv.c   test_ev1527.c    test_csa_frame.c
│   ├── test_hc22000.py  test_pcapng.py   test_ui_fsm.c
│   └── run_tests.sh
└── hardware/  LOOPBACK.md  spyscan_case.scad  generate_case_stl.py
```


---

## D. Build configuration

`firmware/coproc/sdkconfig.defaults`:



`firmware/bringup/sdkconfig.defaults` adds `CONFIG_ESP_WIFI_CSI_ENABLED=y`, `CONFIG_DRIVER_RMT_ENABLED=y`, `CONFIG_SPYSCAN_PEER=n`.

`firmware/peer/sdkconfig.defaults` (build variant): same as bringup but `CONFIG_SPYSCAN_PEER=y`, plus `CONFIG_ESP_WIFI_FTM_RESPONDER=y`.

`firmware/coproc/main/CMakeLists.txt` lists every `.c`, `PRIV_REQUIRES mbedtls bt esp_wifi esp_timer driver`.

---

## E. Protocol

One header, `firmware/common/spyscan_proto.h`, included by all three firmwares.

Records `R,<type>,<t_ms>,...` — `\n` terminated, ASCII, no spaces in fields.

| Type | Fields | Meaning |
|---|---|---|
| `I` | `key,value...` | info/status |
| `A` | `ch,bssid,rssi,ssid` | AP discovered |
| `B` | `ch,mac,txB,txn,rxB,rxn,rssi,role,bssid,h0..h3` | per-MAC bin |
| `P` | `ch,len` | focused per-packet |
| `V` | `ch,mac,rssi,vendor` | WPS IE identity |
| `H` | `COPROC_ALIVE` / `BRINGUP_ALIVE` | heartbeat 1 Hz |
| `L` | `count,type,rssi,dist_cm` | tracker |
| `S` | `freq_khz,rssi_i,rssi_m,rssi_p,var10,duty,threat,name` | sub-GHz sample |
| `M` | `label` | marker echo |
| `K` | `bssid,da,n,reason` | kick issued |
| `Q` | `state` | 0 idle / 1 deauth / 2 beacon |
| `E` | `bssid,sta,msg,hex` | EAPOL |
| `C` | `energy,base,dev,motion` | CSI |
| `X` | `kind,round,result` | BLE |
| `G` | `freq_khz,symbols,op` | sub-GHz rec/play/jam |
| `F` | `bssid,sta,dt_ms,verdict` | fingerprint |
| `W` | `bssid,count` | hostile deauther |
| `R` | `bssid,rtt,dist_cm,rssi,n` | FTM |
| `Y` | `ssid,seen\|answered` / `csa,ch,n` | probe harvest / CSA |
| `Z` | `bssid,ssid,src` | hidden SSID |
| `U` | `bssid,sta,dev,mod,mfr,ser` | WPS M1 |
| `J` | `WPA*01*...` | hashcat line |
| `N` | `bssid,delta,SPOOF_SUSPECT` | seq anomaly |
| `T` | `bpm,snr,fill` | vitals |
| `D` | `class,freq,duty` | IR fingerprint |
| `O` | `dist_cm,px,fill` | optical range |
| `A2` | `technique,source` | self-detection |
| `ST` | `module,PASS\|FAIL` | self-test |
| `PG` | `name,step,state` | peer state (bringup→host) |
| `SE` | `test_id,PASS\|FAIL,detail` | peer assertion |

Commands to coproc:

```
ch <1..13> | hop <ms> | bin <ms> | focus <mac|off> | mark <l> | stat | reset
atk deauth <bssid> <sta|all> <n> <reason> | atk beacon <n> | atk stop
cap start|stop
csi on|off | vitals on|off
ble on <n>|off | ble enum <mac> | findmy <n>|off
subghz 315|433|868|sweep|off|init|retry
subghz rec <ms> | subghz play <n> | subghz jam on|off | subghz decode
karma on|off | hunt on|off | csa <bssid> <ch> <n>
pmkid <bssid> | seqwatch on|off | evil start|stop | sae <bssid> <n>
ftm <bssid> <ch> | selftest
```

Commands to bringup:

```
peer ap start <ssid> <psk>|stop | peer hidden start|stop
peer sta connect <ssid> <psk>|disconnect
peer probe <ssid> <n> | peer adv start|stop | peer adv mac-rotate <ms>
peer ftm responder on|off | peer scan dump | peer stream <kbps>
peer assert <test_id> <condition> | peer reset
range cal <cm> | range off | ir probe | strobe <hz> <ms> | report dump
```

---

## F. Method catalogue

Implement all. Each has an ID, a spec, and an acceptance test in section I.

### Optical

**M01 Active retroreflection.** Strobe ring (GPIO2) and off-axis (GPIO14) alternately at 3.5 Hz. `D = max(0, ON−OFF)` on luma. 5×5 box blur, threshold at `μ+3.2σ`. Reject blobs with circularity `4πA/P² < 0.45` and area outside 6..900 px. Reticle snaps to centroid, hysteresis 3 frames.

**M02 NIR hunter.** LEDs off. Threshold `P ≥ 110 DN` and `SNR ≥ 3.8σ`. Purple reticle. Simultaneously poll YS-IRTM demod on GPIO3 for 38 kHz presence.

**M03 Spot area ranging.** `d = d0·sqrt(A0/A)`. Reject `fill < 0.35` or `A > 900`. Calibrate at 100 cm. Clamp 8..400 cm, ±20% inside 3 m.

**M04 Polariser assist.** Software measures glare delta between analyser parallel and crossed; reports a scalar and a HUD hint. No new hardware control.

**M05 Aperture polygon.** Circularity and vertex count via contour chord approximation; 5..9 vertices raises confidence by +15.

**M06 Rolling-shutter phase (experimental).** Strobe at 100 kHz, measure band phase offset; report `PHASE_CM` with confidence. May be marked SKIP.

**M07 IR PWM fingerprint.** RMT edge capture on GPIO3, 200 ms window, classify `dc_array` / `modulated_38k` / `pwm(freq,duty)`.

**M08 IR jam / AGC pump.** 38 kHz carrier via LEDC on GPIO3. Pre-roll 80 ms, drop carrier, capture within 80 ms.

### 2.4 GHz

**M10 Harvest.** Promiscuous AP/STA tables, 64 MACs, LRU. Beacon → SSID + PMF hint.

**M11 Deauth/disassoc burst.** 30-byte frames incl. FCS. `0xC0` then `0xA0` per iteration, 1 ms spacing, cap 64. Alternate reason `0x07`/`0x02`. Suppress self-echo for `n·4+60` ms.

**M12 Beacon flood.** 12 bait SSIDs, locally-administered BSSID per frame, 4 ms spacing.

**M13 Hidden SSID.** Parse assoc/reassoc (offset 28) and probe response (offset 36). Provoke with a broadcast kick.

**M14 KARMA.** On probe request, emit probe response with the requested SSID, BSSID derived from requester MAC.

**M15 CSA herd.** Beacon from target BSSID carrying tag 37 (`01, newch, count`) plus tag 3, 20 ms spacing, default 12.

**M16 EAPOL capture.** LLC/SNAP `AA AA 03 00 00 00 88 8E` at `24 + (tods&&fromds ? 6 : 0)`. Classify msg 1..4 from key-info bits (`0x0080` ACK, `0x0001` MIC, `0x0002` Secure). Emit hex.

**M17 Clientless PMKID.** Auth (`0xB0`, open, seq 1) → 8 ms → assoc (`0x00`) with RSN IE carrying PMKID count 1 and a dummy. Extract KDE `DD 14 00 0F AC 04` from M1 key data. Emit `WPA*01*PMKID*AP*STA*SSID_HEX***`.

**M18 WPS M1 identity.** Parse TLVs `0x1011`/`0x1021`/`0x1023`/`0x1042` from M1 key data. Emit sanitised.

**M19 CSI presence.** `esp_wifi_set_csi_config` + `set_csi(true)`. Energy `sqrt(Σv²)`, EMA baseline α=0.002, deviation α=0.05. Motion band from deviation ratio 1.4/2.0/3.0.

**M20 CSI vitals.** 300-sample 10 Hz ring, DC block, Goertzel 0.10–0.70 Hz step 0.02, peak SNR > 4.0, accept 0.13–0.45 Hz. Report bpm.

**M21 FTM ranging.** `esp_wifi_ftm_initiate_session`, 32 frames, burst 2, `use_get_report_api`. `dist_cm = mean_rtt * 1.5`.

**M22 Sequence spoof.** Track 12-bit seq per BSSID from beacons only. `|delta| > 8` twice → `SPOOF_SUSPECT`.

**M23 Camera fingerprint.** Passive GOP score from large-frame interval CV (`100 − cv·250`). Active: kick, then classify `rekey` / `data_return` / `NO_RESPONSE` inside 4 s.

**M24 Auto-escalation.** On `NO_RESPONSE` with `rsn` set, issue `csa_herd(bssid, ch±5, 12)` and verdict `NO_RESPONSE_CSA`.

**M25 Self-detection.** ≥15 fresh locally-administered BSSIDs in 3 s → `BEACON_FLOOD`. Probe response for an unprobed SSID → `KARMA`. Deauth storm from `W`, spoof from `N`. Expose a 0..100 score.

**M26 Evil twin + captive portal.** APSTA. Clone SSID of a harvested AP, DHCP server, DNS sinkhole answering every query with our IP, minimal HTTP portal. Captive-portal detection IEs (RFC 8910). Report associations.

**M27 SAE commit flood.** Forged authentication frames, algo 3, seq 1, group 19, random scalar/element, 10 ms apart. Report when the target's auth responses slow or drop.

### Sub-GHz

**M30 Adaptive bug sweep.** Narrow `MDMCFG4 = 0x68`. Floor EMA α=0.02, carrier threshold `floor + 9 dB`. Bug gate `duty ≥ 80 && variance ≤ 2.5 && mean ≥ threshold`. Emit `S` on threat or every 500 ms only.

**M31 OOK record/replay.** `PKTCTRL0 = 0x32`, `IOCFG2 = 0x0D`, `IOCFG0 = 0x2E`, `FREND0 = 0x10`, `MDMCFG2 = 0x30`. RMT TX channel first, then RX, both DMA, 1 MHz resolution. Reject < 24 symbols. Replay 5×, 20 ms apart.

**M32 OOK jam.** Single 250/250 µs symbol, `loop_count = -1`. LEDC fallback at 2 kHz if RMT allocation failed.

**M33 EV1527/PT2262 decode.** 24-bit PWM, sync ~31·T, bit = short-high/long-low or inverse. Emit `G,<freq>,<bits>,decode`.

**M34 RSSI compass.** `dRSSI/dt` EMA, `^^ WARMER ^^` / `vv COLDER vv`.

### BLE

**M40 Tracker detect.** OUI `0x004C` Apple, `0x0075` Samsung, `0xA4C1` Tuya. Distance from RSSI, clamp 10..999 cm.

**M41 Adv flood.** 31-byte Continuity proximity-pair and Fast Pair payloads, random static address per round.

**M42 FindMy spoof.** mbedTLS P-224 keypair, 35-byte extended advertisement `1E FF 4C 00 12 19 00 <28-byte X>`, `NONCONN_NONSCANNABLE_UNDIRECTED`, 1M primary / 2M secondary.

**M43 GATT enumeration.** Connect to a target, dump service and characteristic UUIDs with properties, disconnect.

**M44 MAC churn detect.** Count distinct random addresses per 10 s; > 12 → `BLE_CHURN`.

### Cross-layer

**M50 Optical↔RF correlation.** Marker-timestamped strobe epochs vs bitrate. Superposed epoch analysis, 500-iteration permutation, report surge ratio and p.

**M51 Forced I-frame.** Kick while strobing; measure bitrate delta before/after.

**M52 Session report.** JSON + pcapng + 22000 bundle written by the host tool.

---

## G. Test architecture — no dependent devices

Three layers.

### L1 — host unit tests (`sim/test/`, no hardware)

Pure functions compiled natively, run by `run_tests.sh`, must be green before any flash:

`test_goertzel.c` (synthesise 0.25 Hz, assert peak), `test_seqdelta.c`, `test_pmkid_kde.c` (known-good M1 blob), `test_wps_tlv.c`, `test_ev1527.c`, `test_csa_frame.c` (byte-exact), `test_hc22000.py` (format regex), `test_pcapng.py` (round-trip), `test_ui_fsm.c` (screen transitions).

### L2 — hardware loopback (bringup as peer)

The bringup board, built with `CONFIG_SPYSCAN_PEER=y`, exposes the `peer` commands. It can be an AP, a hidden AP, a probing STA, a BLE advertiser, an FTM responder, a paced stream source, and a scan collector. It asserts on its own observations and emits `SE`.

Example — M11 deauth, fully self-contained:

```
peer reset
peer ap start SpyScanTest spy12345
peer sta connect SpyScanTest spy12345
peer assert M11 WAIT_DISCONNECT 3000
   → coproc: atk deauth <peer_bssid> all 6 0x07
peer emits SE,M11,PASS,disconnected_in_812ms
```

Example — M21 FTM, distance is known to be < 200 cm because both boards are in the same case:

```
peer ftm responder on
coproc: ftm <peer_bssid> <ch>
assert SE,M21,PASS,dist_cm=3
```

Example — M31 sub-GHz, GPIO5 jumped to GPIO6:

```
coproc: subghz rec 2000        # captures its own earlier burst
coproc: subghz play 3
coproc: subghz decode          # symbols must round-trip
assert SE,M31,PASS,symbols_match
```

Example — M01/M03 optical, mirror at 20 cm:

```
coproc: strobe 3.5 2000
peer: range cal 20
assert SE,M03,PASS,dist_cm=20±6
```

### L3 — bench (optional)

Real phone, real AP, real remote. Adds confidence, not gating.

### Runner

`tools/e2/loopback.py` opens both serial ports, sequences commands, collects both streams, evaluates assertions, writes `results/<test_id>.json` and a JUnit XML. `run_all.sh` executes L1 then every L2 test in catalogue order and fails on any FAIL.

`assert_lib.py` primitives: `expect_record(port, type, field_match, timeout)`, `expect_absence`, `expect_sequence`, `expect_numeric_in_range`, `expect_regex`.

---

## H. UI specification

Make new screen for new features, 

Screen | Contents |
---|---|
Splash | logo, version, battery, `PEER` badge if peer build |
 Diagnostics | heap, uptime, drops, channel, hostile score, selftest launcher |
 Cat's-eye | live luma view, reticle, confidence, `CAL` / `RANGE` |
 NIR hunter | darkened view, purple reticle, 38 kHz indicator |
 Range | distance readout, fill bar, calibration state |
 Wi-Fi radar | warmer/colder arrows, target MAC, RSSI sparkline |
 Offensive | selected BSSID, kick count, reason, `KICK` / `BEACON` / `HERD` / `PROBE` |
 Harvest list | AP and STA rows, RSSI bars, PMF icon, hidden marker |
 Capture | EAPOL counter per message, PMKID lines, WPS identity, `CAPTURE` toggle |
 Sub-GHz | 8-epoch waterfall, freq, threat banner, `REC` / `PLAY` / `JAM` |
 BLE | tracker list with distance, `SPAM` / `FINDMY` / `ENUM` |
 Vitals | bpm, SNR bar, 60 s CSI sparkline |
 Hostile RF | per-technique hit counts, source MACs |
 Report | record counts, `EXPORT` |

Navigation: UP/DOWN move, SELECT acts, long-SELECT is contextual alt, BACK returns, double-BACK is panic stop (sends `atk stop`, `subghz jam off`, `findmy off`, `csi off`).

Colour semantics: green confirmed, amber probable, red hostile, blue passive, grey idle. Banners are 14 px, full width, auto-dismiss 2 s.

Screens must degrade: if a module reports FAIL at boot, its screen shows `MODULE DOWN` and its actions are disabled rather than hanging.


---

## I. Acceptance matrix

Every row must reach PASS or `SKIP(reason)`.

| ID | Test | Pass condition |
|---|---|---|
| M01 | mirror + strobe | blob found, circularity ≥ 0.45 |
| M02 | peer IR LED on | reticle locks, `D` class non-idle |
| M03 | `range cal 20`, mirror | `O` within 20±6 cm |
| M05 | M01 blob | vertex count 5..9, confidence +15 |
| M07 | peer IR PWM 1 kHz | `D,pwm,1000,±10` |
| M08 | jam 200 ms then capture | blob area increases ≥ 20% |
| M10 | peer AP + STA | `A` and `B` records for both |
| M11 | peer STA connected | `SE,M11,PASS`, disconnect < 3 s |
| M12 | peer scan dump | all 12 bait SSIDs present |
| M13 | peer hidden AP + kick | `Z` with exact SSID |
| M14 | peer `probe SpyScanTest` | `Y,...,answered`, peer sees response |
| M15 | peer STA on ch 1, herd to 6 | peer reports ch 6 |
| M16 | peer STA + `atk deauth` | `E` messages 1..4 |
| M17 | peer AP, `pmkid` | `J` matching `^WPA\*01\*[0-9a-f]{32}\*` |
| M18 | peer WPS M1 inject | `U` with `dev=SpyScanPeer` |
| M19 | peer beacon 10 Hz, hand wave | `C` motion > 0 within 10 s |
| M20 | L1 synthetic 0.25 Hz | Goertzel peak at 15 ±2 bpm |
| M21 | peer FTM responder | `R` dist < 200 cm |
| M22 | peer forged seq jump | `N` SPOOF_SUSPECT |
| M23 | peer paced stream + kick | `F` GOP score ≥ 60, then `rekey` |
| M24 | peer AP with RSN, no return | `F` NO_RESPONSE_CSA and `Y,csa` |
| M25 | coproc floods, peer scans | `A2,BEACON_FLOOD` |
| M26 | peer STA joins twin | peer gets portal page, `I,evil_client` |
| M27 | peer WPA3 AP, `sae` | peer auth churn ≥ 5 in 5 s |
| M30 | quiet room 60 s | floor ≤ −92 dBm, no false threat |
| M31 | GPIO5→6 jumper | symbols round-trip, `SE,M31,PASS` |
| M32 | jam on, RSSI during | `G,jam_on`, no crash 60 s |
| M33 | RMT inject EV1527 | `G,...,decode` exact 24 bits |
| M40 | peer AirTag adv | `L` threat type 1 |
| M41 | coproc flood, peer scans | Apple mfr `4C 00` seen |
| M42 | `findmy 3`, peer scans | type `0x12` + 28-byte payload |
| M43 | peer GATT service | `X,enum,<uuid>` for all |
| M44 | peer mac-rotate 50 ms | `BLE_CHURN` |
| M50 | peer paced stream + strobe | surge ≥ 1.5×, p < 0.05 |
| M51 | kick during strobe | bitrate delta ≥ 2× |
| M52 | full run | bundle contains pcapng + 22000 + JSON |

---

## J. Phases and gates

| Phase | Work | Gate |
|---|---|---|
| 1 | Repo move, `common/`, build configs, all three targets build | `idf.py build` ×3 green |
| 2 | Protocol header, `sc_out`, harvest, selftest skeleton | `selftest` all PASS |
| 3 | Offense core: M11, M12, M15 | L2 green for M11, M12, M15 |
| 4 | Capture: M16, M17, M18, M13, M14 | L2 green for those |
| 5 | Sensing: M19, M20, M21, M22, M23, M24 | L2 green; L1 green |
| 6 | Sub-GHz: M30, M31, M32, M33, M34 | L2 green |
| 7 | BLE: M40, M41, M42, M43, M44 | L2 green |
| 8 | Optical: M01–M08 | L2 green |
| 9 | Cross-layer: M25, M26, M27, M50, M51, M52 | L2 green |
| 10 | UI S0–S13 | `test_ui_fsm` green, manual pass on device |
| 11 | Tools, report, docs | `run_all.sh` fully green |

No phase starts before the previous gate is green.

---

## K. Pitfalls

- RMT: create TX before RX, both DMA; delete channels on any failure; guard retries with a failed flag.
- Do not `sc_out` from the CSI callback.
- Do not run BLE and CSI together.
- FTM needs the target channel explicitly; a stale channel times out silently.
- PMKID SSID offset in an assoc frame is 30, not 28.
- `seq_check` on beacons only, never probe responses.
- CSI and hopping are mutually exclusive; hold the hopper while armed.
- Raw TX ceiling ~200 fps; keep the 4 ms beacon spacing.
- `vitals_feed` assumes 10 Hz; if you change the CSI emit interval, change the Goertzel divisor.
- FindMy needs extended advertising; it does not fit in 31 bytes.
- Every new `.c` must be in `CMakeLists.txt` or the link fails on symbols, not on the file.

---

## L. Definition of done

1. `tools/e2/run_all.sh` exits 0.
2. `sim/test/run_tests.sh` exits 0.
3. All 12 screens reachable, all module-down states degrade cleanly.
4. `hardware/LOOPBACK.md` lets a new person reproduce every L2 test in under 15 minutes.
5. No compiler warnings with `-Wall -Wextra`.
6. `git log` shows one commit per gate with tag.

---

## M. Reporting

At the end of each phase emit:

```
PHASE <n> — GATE <pass|fail>
Methods: <ids> <status>
Tests: <pass>/<total>
Blockers: <none|list>
Next: <phase n+1 | remediation>
```

If a gate fails twice on the same cause, record it as `SKIP(reason)`, note it in the matrix, and proceed.

---

## N. Start

Begin at Phase 1. Do not summarise the plan back. Move the tree, write the build configs, and make all three targets compile before touching a single method.