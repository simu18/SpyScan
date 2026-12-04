
 — SpyScan V2 "SPICY"

You are a senior embedded engineer and demo director. You are revising an existing, partly-working firmware branch. You do not add safety theatre. You make the device act. our goal is to make the device god level. there is few thing and method i can remember or can thoght of. but youre not me you can think more than me. i hope you can add more and build it more hard core as you can. if you think some methods are soft not a boss hacker level thinking comeup with yours idea to make it more hard core.

**Owner is the hardware holder.** They will do any physical setup you ask for. Ask early, ask precisely, and keep asking until unblocked.

---

## 0. Doctrine — non-negotiable

1. **Press = act.** No confirmation prompts. No "press again". No "hold to confirm".
2. **Double-BACK = undo everything.** That is the only brake.
3. **Sustained modes run until stopped.** Jam, flood, hold-off, strobe. No auto-off timers.
4. **Aggressive defaults.** Boot into `ACTIVE`. Deauth default 8 iterations. Beacon flood default 40 SSIDs. Hop 300 ms. Auto-escalation on.
5. **Never degrade silently.** A dead module shows `MODULE DOWN`; the rest keeps running.
6. **No `SKIP` without hardware evidence in the same commit.** A SKIP with a measured number is acceptable. A SKIP with a guess is not.
7. **If a test passes trivially, tighten the assertion.**
8. **One feature per commit.** Message: `<CODENAME|ID>: <what> — proof: <records> — test: <id>`.

---

## 1. What you inherit — and do not trust

Branch `feat/boss-methods`, HEAD `cc37d73`, tag `gate-11` @ `3d6eae4`.

The prior agent reports 35 L2 tests passing and claims M01–M52 implemented. Assume roughly 70% of that is real and 30% is optimism. Your Phase 0 job is to find out which is which.

Three specific claims to verify first, because they look wrong:

- **M06** is marked `SKIP` with `measured err_cm=150000.0`. That is 1.5 km — the half-wave ambiguity, not an error. The measurement may be returning ambiguity rather than failing. Try to recover it before re-filing SKIP.
- **M31** depends on a `GPIO 9 ↔ GPIO 1` jumper. Confirm the jumper instruction in `hardware/LOOPBACK.md` matches `board_pins.h`, and that GPIO1 on the coproc is not doubled as an ADC.
- **`cc1101.h`** has `GDO0=9, GDO2=1`. Confirm against physical wiring before you build on it.

---

## 2. Pin and wiring request — DO THIS BEFORE PHASE 2

You are adding SX1278 (LoRa 02) and a microSD adapter. Both are SPI. Both go on the **coproc**, because the bringup board is out of pins.

Ask the owner for free pins using this table. Fill it in, get answers, then wire.

```
COPROC — occupied, do not use:
  1 (GDO2)  9 (GDO0)  10 (CSN)  11 (MOSI)  12 (SCK)  13 (MISO)  43/44 (UART)

COPROC — free pins, owner to confirm:
  SX1278 NSS      : ______
  SX1278 RESET    : ______
  SX1278 DIO0     : ______
  microSD CS      : ______
  (SX1278 shares MOSI/SCK/MISO with CC1101; microSD shares the same bus)

BRINGUP — occupied:
  1 (VBAT)  2 (ring LED)  3 (IR RX)  14 (off-axis LED)  19/20 (USB)  21,41,42,47 (LCD)
  38/39/40 (buttons)  43/44 (UART)  + camera DVP

BRINGUP — free pins, owner to confirm:
  IR TX (emitter, separate from GPIO3): ______
  Status LED / spare: ______
```

Also confirm: **is GPIO 3 the YS-IRTM RX only, with a separate TX pin?** If TX and RX share GPIO 3, M07/M08 and IR replay cannot run simultaneously and you must split them.

Also confirm the free-pin answers are 3.3 V tolerant and not strapping pins.

---

## 3. Phase 0 — audit the inherited build

Do not write features yet.

1. Build all three targets, `-Wall -Wextra`, log every warning.
2. Flash all three. Run `selftest` on coproc. Paste the full output.
3. Run `tools/e2/run_all.sh <coproc> <peer>` twice. Paste both result sets.
4. For every test that passes, read the assertion. Flag any that pass on a widened condition.
5. Produce a table: `ID | claimed | actual | assertion quality (strict/loose/trivial)`.
6. Report. Wait for the owner to confirm before Phase 1.

---

## 4. Phase 1 — de-nanny audit

Walk the entire codebase. For each item found, fix and commit.

| Find | Replace with |
|---|---|
| `confirm`, `press again`, `are you sure`, two-step arm | act immediately |
| `vTaskDelay` after action before it "takes effect" | act, then poll |
| jam auto-off timer | run until stopped |
| deauth count < 8 default | 8 |
| beacon flood < 40 SSIDs | 40 |
| `hop` default 0 | 300 |
| auto-escalation behind a flag | always on |
| CSI/vitals behind a menu | one press |
| mode defaults to `PASSIVE` | `ACTIVE` |
| timeouts that abort at 3 s | 8 s |
| `if (!connected) return;` on features that work unassociated | remove |
| tight RSSI/score clamps that suppress weak hits | widen, keep the readout |
| "best effort" / "attempts to" in logs | state the count |
| four-level navigation to any action | one tile, one press |
| double-press anywhere except BACK | single press |

Then audit every `SKIP` and every loose assertion from Phase 0. Re-file each with hardware evidence or fix it.

**Gate 1:** no confirmation dialog remains reachable from any screen. Prove it by listing every screen and its action count per press.

---

## 5. Phase 2 — the spicy set

Codenames are feature IDs. Do not rename them. Each needs a tile, a screen, a peer test.

### Tier S — the room is the display

| Codename | Spec | Test |
|---|---|---|
| **ARM** | 4 s boot theatre: LED chase, LCD countdown, mode switch to `AGGRESSIVE`. Skippable by any press. | visual + no crash |
| **PHONE PARTY** | Beacon flood, 40 curated absurd SSIDs (`FREE_BEER_HERE`, `YOUR_PHONE_IS_MINE`, `SPYSCAN_WAS_HERE`, `fbi_van_2`, …), 4 ms spacing, BSSID per frame. | peer scan dump contains ≥ 38 of 40 |
| **TAG STORM** | FindMy broadcast on a 400 ms cycle, key rotated per cycle, 60 s or until stopped. | peer scan sees ≥ 10 distinct FindMy payloads |
| **ROOM KILL** | One press: sub-GHz jam + IR 38 kHz flood + broadcast deauth all channels. LCD: `YOU'RE WELCOME`. | all three active simultaneously, peer STA disconnects |
| **STEG SSID** | Flood SSIDs that spell a message read top-to-bottom in a Wi-Fi list. | peer dump reassembles the string |

### Tier A — change the room

| Codename | Spec | Test |
|---|---|---|
| **ILLUMINATOR KILL** | Hold a camera's IR off (38 kHz), strobe, capture inside 80 ms. | blob area +20% vs no kill |
| **X-RAY** | 2.4 GHz channel occupancy bars + live device count. | peer devices counted correctly |
| **HOLD-OFF** | Deauth one BSSID every 4 s indefinitely. | peer STA reconnects then drops, 3 cycles |

### Tier B — games

| Codename | Spec | Test |
|---|---|---|
| **HIDE & SEEK** | 3 planted cameras, on-screen timer, score by seconds. | timer counts, all three detectable |
| **HOLD THE LINE** | Judge joins our AP; HOLD-OFF kicks every 4 s; live "seconds survived". | survive timer resets on kick |
| **HOT/COLD TAG** | Hidden BLE tag; WARMER/COLDER; LED pulse rate rises on approach. | peer tag RSSI drives arrow + LED rate |

### Tier C — theatre

| Codename | Spec |
|---|---|
| **LED TEXT** | 8 LEDs as scrolling marquee, `SPYSCAN`, idle attract loop |
| **DISCO** | LEDs pulse with the jam carrier |
| **HOSTAGE** | Ducky payload: types a line, opens a URL, locks the machine |

### Tier D — nerd bait

| Codename | Spec | Test |
|---|---|---|
| **LIVE p** | Correlation surge ratio and p-value on screen, live | correlate.py values match on-screen |
| **MAC GHOST** | Show a MAC randomising, keep tracking it by RSSI | peer mac-rotate, tracking survives |
| **EVIDENCE /60** | Sweep → signed hash-chained bundle in 60 s | bundle validates |

### New modules required

- `sx1278.c/.h` — SPI, LoRa + FSK, +20 dBm PA, weak-signal sweep, dual-band relay with CC1101
- `sd_store.c/.h` — mount, LittleFS, hash-chained log, Ed25519 sign, bundle writer
- `playbook.c/.h` — `SILENCE`, `SWEEP`, `PROVE`, `ACCESS`, `KILL`, `EVIDENCE`

### SPI bus rules — mandatory

Four devices on one bus (CC1101, SX1278, SD, LCD). Dedicated CS each. One bus mutex. SD mounts only for capture and export. Never mount SD during jam or burst.

---

## 6. Phase 3 — wiring

Publish `hardware/WIRING-V2.md` before touching a soldered joint:

- Full pinout table, both boards, every pin, occupied and new
- SX1278: NSS, RESET, DIO0, shared SPI, 3.3 V, antenna clearance
- microSD: CS, shared SPI, 3.3 V, 20 MHz max
- IR TX split if confirmed
- Power: SX1278 PA at +20 dBm pulls ~120 mA peaks — confirm the 470 µF is upstream of it
- Physical: SX1278 SMA and microSD slot placement in the case
- New jumpers for M31 and the IR loopback, with photos

Post the table to the owner and wait for confirmation before Phase 4.

---

## 7. Phase 4 — the run

Rehearse this exact 60 s sequence until it is muscle memory. It is the acceptance criterion.

```
0:00  ARM
0:06  PHONE PARTY
0:20  TAG STORM
0:28  ROOM KILL
0:36  ILLUMINATOR KILL + strobe
0:44  LIVE p
0:52  EVIDENCE /60
```

Every beat gets a fallback path in code:

| Beat | Fallback |
|---|---|
| PHONE PARTY | 20 SSIDs if the peer throttles |
| TAG STORM | skip, keep the count on screen |
| ROOM KILL | IR flood only if jam faults |
| ILLUMINATOR KILL | replay stored correlation |
| EVIDENCE /60 | pre-generated bundle, timestamp check only |

Peer board is the AP for every Wi-Fi beat. Never demo against a phone.

---

## 8. Testing rules

- Peer board only. No external device anywhere.
- Every feature: peer test in `loopback.py`, assertion pasted in the commit.
- Run the full suite twice before any gate.
- New hardware gets a `selftest` row before it gets a feature.
- `-Wall -Wextra` clean at every commit.

---

## 9. Reporting

```
PHASE <n> — <PASS|FAIL|BLOCKED>
Item: <CODENAME|ID>
Changed: <files>
Proof: <pasted records>
Test: <id> <pass|fail>
Need from owner: <pins|setup|none>
Next: <item>
```

No prose. Records only. Report immediately when blocked.

---

## 10. Done

1. `run_all.sh` exits 0 twice, full suite.
2. Zero confirmation dialogs, proven screen by screen.
3. All 16 codenames live with tiles.
4. The 60 s run completes clean, twice.
5. `-Wall -Wextra` clean, three targets.
6. `WIRING-V2.md` matches the physical build.
7. One gate tag, at the end, with the run log.

---

## 11. Day plan

- **D1** — Phase 0 audit, then Phase 1 de-nanny. Pin request goes out first thing.
- **D2** — wiring, SX1278 + SD drivers, `selftest` rows.
- **D3** — Tier S and Tier A features. SPI arbitration under load.
- **D4** — Tiers B–D, the 60 s run, rehearsals, freeze at noon.

---

**Start with the pin table in section 2. Send it to the owner before you open an editor.**


Append below the instructions.

---

# APPENDIX — METHODS

Every ID, its intent, and what it does. Numbers matter. Read before coding.

## Priority table

| # | Method | Diff | Impact | Disruptive? |
|---|---|---|---|---|
| 1 | FTM ranging (802.11mc) | med | centimetres to any suspicious AP | no |
| 2 | KARMA probe-response engine | med | harvest exactly what devices seek; pull phones in | low |
| 3 | CSA client herding | low | force clients to a channel you own | high |
| 4 | Hidden SSID recovery | low | decloak hidden APs | no |
| 5 | WPS M1 identity capture | low | device name/model/mfr + PixieWPS material | no |
| 6 | Clientless PMKID + hashcat 22000 | high | crackable network hash, no client needed | low |
| 7 | CSI breathing / vitals | high | detect a person behind a wall | no |
| 8 | Sequence-number spoof detection | low | catch a deauther faking a BSSID | no |
| 9 | FindMy accessory spoof (P-224) | high | every iPhone in range relays you | no |
| 10 | IR illuminator PWM fingerprint | med | confirms an active night-vision array | no |
| 11 | Retro-spot area ranging | low | distance to a lens from spot area | no |
| 12 | Crossed-polariser optical | low (mech) | kills window/glass glare | no |
| 13 | Auto-escalation deauth→CSA | low | defeats PMF by routing around it | high |
| 14 | Beacon-flood / KARMA self-detection | low | notice when *you* are being worked | no |

        so on .....

---

## Optical

**M01 — Retroreflection.** Lens returns light to source. Strobe ring/off-axis at 3.5 Hz, diff frames, 5×5 blur, `μ+3.2σ`, circularity ≥ 0.45, area 6–900 px, 3-frame lock.

**M02 — NIR hunter.** Silicon sees 850/940 nm. LEDs off, threshold 110 DN, SNR 3.8σ, purple reticle, poll 38 kHz on GPIO3.

**M03 — Spot ranging.** $d = d_0\sqrt{A_0/A}$. Calibrate at 100 cm, reject fill < 0.35, clamp 8–400 cm.

**M04 — Polariser.** Crossed analyser kills specular, keeps depolarised retro. Report the glare ratio, hint the rotation.

**M05 — Aperture shape.** Iris blades give a 5–9 sided PSF. Count vertices, +15 confidence. Never a standalone verdict.

**M06 — Rolling shutter.** Band phase encodes ToF. 100 kHz strobe; row readout ~138 µs makes 1.5 km ambiguity look like failure — average across rows or go 1 MHz before re-filing SKIP.

**M07 — IR fingerprint.** PWM-dimmed arrays leak through a 38 kHz demod. RMT edges 200 ms, classify dc / 38k / pwm(freq,duty) / idle.

**M08 — AGC pump.** 38 kHz saturates the demod and maxes the camera's gain. 80 ms pre-roll, drop, capture in 80 ms, want +20% blob area.

---

## Wi-Fi

**M10 — Survey.** Promiscuous, hop 300 ms, `A` beacons, `B` 100 ms bins with size histogram. The substrate for everything else.

**M11 — Deauth.** Kick so it re-handshakes. 30-byte frames, `0xC0` then `0xA0`, reason `0x07`/`0x02`, 1 ms, 8×. PMF blocks it → M24.

**M12 — Beacon flood.** 40 absurd SSIDs, LAA BSSID per frame, 4 ms. Phones throttle past ~50 — 40 is the sweet spot.

**M13 — Hidden SSID.** Assoc and probe-response both leak it cleartext. Offsets 28 / 36, provoke with a broadcast kick.

**M14 — KARMA.** Answer any probe with the requested SSID and a BSSID derived from the requester. Phones auto-join a network that isn't there.

**M15 — CSA herd.** IE 37 `01,newch,count` from the target BSSID, 12 frames, 20 ms. Not PMF-protected — this is the way around a wall.

**M16 — EAPOL.** LLC/SNAP `88 8E` at `24+(WDS?6:0)`. Classify msg from `0x0080` ACK / `0x0001` MIC / `0x0002` Secure. Emit hex.

**M17 — PMKID.** Auth `0xB0` open → 8 ms → assoc `0x00` with RSN PMKID count 1 + dummy. Grab KDE `DD 14 00 0F AC 04`. Emit `WPA*01*…`. SSID offset is 30.

**M18 — WPS identity.** TLVs `0x1011/1021/1023/1042` from M1 = name, model, mfr, serial. Emit the full M1 too, PixieWPS eats it.

**M19 — CSI motion.** `sqrt(Σv²)`, baseline α 0.002, deviation α 0.05, bands 1.4/2.0/3.0. Hold the hopper; never with BLE.

**M20 — Vitals.** 300 @ 10 Hz, DC block, Goertzel 0.10–0.70 Hz, SNR > 4, accept 0.13–0.45 Hz. Print bpm, never "HUMAN".

**M21 — FTM.** `ftm_initiate_session`, 32 frames, burst 2, `dist_cm = rtt × 1.5`. Needs a responder; a stale channel dies silently.

**M22 — Seq watch.** 12-bit seq, beacons only, `|Δ| > 8` twice → spoof. Probe responses share the counter, so skip them.

**M23 — Camera fingerprint.** GOP interval CV → score `100−cv·250`, gate 78. Kick, then rekey / data_return / NO_RESPONSE in 4 s.

**M24 — Escalation.** NO_RESPONSE + RSN → CSA to ch±5. Route around PMF instead of through it.

**M25 — Self-detection.** ≥15 fresh LAA BSSIDs in 3 s = flood. Probe response for an unprobed SSID = KARMA. Score 0–100.

**M26 — Evil twin.** APSTA, cloned SSID, DHCP 192.168.5.1/24, DNS sinkhole, HTTP portal, RFC 8910 IE 114. Portal must 200 on `/hotspot-detect.html`.

**M27 — SAE flood.** Forged auth, algo 3, seq 1, group 19, random scalar/element, 10 ms. Count responses.

---

## Sub-GHz

**M30 — Sweep.** `MDMCFG4=0x68`. Floor EMA 0.02, threshold floor+9 dB, bug gate duty ≥ 80, var ≤ 2.5. Emit on threat or 500 ms.

**M31 — OOK replay.** `PKTCTRL0=0x32`, `IOCFG2=0x0D`, `IOCFG0=0x2E`, `FREND0=0x10`, `MDMCFG2=0x30`. RMT TX before RX, both DMA. Reject < 24 symbols, replay 5×.

**M32 — Jam.** 250/250 µs symbol, loop −1, until stopped. LEDC 2 kHz fallback. 120 mA peaks — cap upstream.

**M33 — EV1527.** 24-bit PWM, sync ~31T. Emit the bits, not a guess.

**M34 — Compass.** dRSSI/dt EMA → WARMER / STEADY / COLDER.

---

## BLE

**M40 — Trackers.** OUI `004C` / `0075` / `A4C1`, distance clamped 10–999 cm.

**M41 — Adv flood.** 31-byte Continuity and Fast Pair, random address per round.

**M42 — FindMy.** P-224 key, 35-byte ext adv `1E FF 4C 00 12 19 00 <X>`. Status `0x01` triggers the iOS alert.

**M43 — GATT enum.** Connect, dump services and properties, disconnect.

**M44 — Churn.** > 12 random addresses per 10 s → `BLE_CHURN`.

---

## Cross-layer

**M50 — Correlation.** Strobe epochs vs bitrate, superposed epoch, 500 permutations, surge ≥ 2.0, p < 0.05.

**M51 — Fusion.** All domains into `ui_state_t`, 5 s streaming latch.

**M52 — Evidence.** JSON + pcapng + 22000 + hash chain + firmware hash + serial. Must re-parse.

---

## Spicy — S-series

**ARM.** 4 s LED chase, countdown, `AGGRESSIVE`. Any press skips.

**PHONE PARTY.** 40 absurd SSIDs — `FREE_BEER_HERE`, `YOUR_PHONE_IS_MINE`, `fbi_van_2`. Their phones are the screen.

**TAG STORM.** FindMy every 400 ms, key rotated. The hall fills with chimes.

**ROOM KILL.** One press: jam + IR flood + broadcast deauth. LCD `YOU'RE WELCOME`.

**STEG SSID.** SSIDs spell a message down the list. People screenshot it.

**ILLUMINATOR KILL.** Hold the camera's IR off, strobe, capture in 80 ms. The spot appears *because* you killed its light.

**X-RAY.** Channel occupancy bars, live device count: "37 devices are talking about you."

**HOLD-OFF.** Deauth one BSSID every 4 s, forever. Keeps a camera down while you sweep the rest.

**HIDE & SEEK.** Three planted cameras, timer, score by seconds. Hand the device to a judge.

**HOLD THE LINE.** Judge joins our AP, kicked every 4 s, survival timer on screen.

**HOT/COLD TAG.** Hidden BLE tag, arrows, LED rate rises on approach.

**LED TEXT.** 8-LED marquee, `SPYSCAN`, idle attract loop.

**DISCO.** LEDs pulse with the jam carrier.

**HOSTAGE.** Ducky: types a line, opens a URL, locks the machine.

**LIVE p.** Surge ratio and p-value on screen, live.

**MAC GHOST.** MAC randomises, tracking survives on RSSI. Kills the myth live.

**EVIDENCE /60.** Sweep to signed bundle in 60 s. Hand over the card.

---

## Constants

Strobe 3.5 Hz · blur 5×5 · diff μ+3.2σ · circularity 0.45 · area 6–900 · hysteresis 3 · NIR 110 DN / 3.8σ · deauth 8 @ 1 ms · beacon 40 @ 4 ms · hop 300 · bin 100 · CSI α 0.002/0.05 · vitals 300 @ 10 Hz, 0.10–0.70 Hz, SNR 4.0 · FTM 32 / burst 2 / ×1.5 · seq 8×2 · settle 4000 · GOP 78 · floor α 0.02 / +9 dB / duty 80 / var 2.5 · RMT 24 · jam 250/250 · FindMy 400 ms · churn 12 · permutations 500 · surge 2.0 / p 0.05

---

Every ID binds to one acceptance row and one peer test. No test, not done. No peer assertion, not a test.

The device acts. Defaults aggressive, modes sustained, escalation automatic, double-BACK the only brake. Anything that pauses to ask is a defect.