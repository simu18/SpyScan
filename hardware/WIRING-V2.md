# SpyScan V2 ("SPICY") Hardware Wiring Specification (`WIRING-V2.md`)

> [!IMPORTANT]
> **Publish-Before-Solder Gate (Phase 3):** Review and confirm every pin, rail, and capacitor placement below before touching a soldered joint.

---

## 1. Full Pinout Table — Board 1 (`bringup` — ESP32-S3-N16R8 CAM UI Master)

| GPIO | Direction / Bus | Function | Status | Notes |
|---|---|---|---|---|
| **1** | Analog In (`ADC1_CH0`) | `PIN_VBAT_SENSE` | Occupied | 100 kΩ / 100 kΩ divider from Li-Po `+` |
| **2** | Digital Out (PWM/GPIO) | `PIN_LED_AXIS` | Occupied | On-axis 6× LED ring via AO3400 MOSFET gate |
| **3** | Digital In (`RMT` RX) | `PIN_IR_RX` | Occupied | **RX-only** from YS-IRTM `TXD`: `TXD ─ 1kΩ ─┬─► GPIO 3`, `┬─ 2kΩ ─► GND` |
| **4** | I2C `SDA` | `PIN_CAM_SIOD` | Occupied | OV3660 SCCB data |
| **5** | I2C `SCL` | `PIN_CAM_SIOC` | Occupied | OV3660 SCCB clock |
| **6** | Digital In | `PIN_CAM_VSYNC` | Occupied | OV3660 VSYNC |
| **7** | Digital In | `PIN_CAM_HREF` | Occupied | OV3660 HREF |
| **8** | Digital In | `PIN_CAM_D2` | Occupied | OV3660 D2 |
| **9** | Digital In | `PIN_CAM_D1` | Occupied | OV3660 D1 |
| **10** | Digital In | `PIN_CAM_D3` | Occupied | OV3660 D3 |
| **11** | Digital In | `PIN_CAM_D0` | Occupied | OV3660 D0 |
| **12** | Digital In | `PIN_CAM_D4` | Occupied | OV3660 D4 |
| **13** | Digital In | `PIN_CAM_PCLK` | Occupied | OV3660 PCLK |
| **14** | Digital Out | `PIN_LED_OFF` | Occupied | Off-axis 2× LED pair via AO3400 MOSFET gate |
| **15** | Clock Out | `PIN_CAM_XCLK` | Occupied | OV3660 XCLK |
| **16** | Digital In | `PIN_CAM_D7` | Occupied | OV3660 D7 |
| **17** | Digital In | `PIN_CAM_D6` | Occupied | OV3660 D6 |
| **18** | Digital In | `PIN_CAM_D5` | Occupied | OV3660 D5 |
| **21** | `SPI2` `MOSI` | `PIN_LCD_MOSI` | Occupied | 2.4" ILI9341 TFT MOSI |
| **38** | Digital In (Pull-up) | `PIN_BTN_UP` | Occupied | Front Left tactile button → GND |
| **39** | Digital In (Pull-up) | `PIN_BTN_SEL` | Occupied | Front Center tactile button → GND |
| **40** | Digital In (Pull-up) | `PIN_BTN_BACK` | Occupied | Front Right tactile button → GND |
| **41** | `SPI2` `CS` | `PIN_LCD_CS` | Occupied | ILI9341 Chip Select |
| **42** | Digital Out | `PIN_LCD_DC` | Occupied | ILI9341 Data/Command |
| **43** | `UART1` `TX` | `PIN_COPROC_TX` | Occupied | Cross-wired to Board 2 `GPIO 44` (`RX`) |
| **44** | `UART1` `RX` | `PIN_COPROC_RX` | Occupied | Cross-wired from Board 2 `GPIO 43` (`TX`) |
| **47** | `SPI2` `SCLK` | `PIN_LCD_SCLK` | Occupied | ILI9341 SPI Clock |

---

## 2. Full Pinout Table — Board 2 (`coproc` — ESP32-S3-DevKit N8R2 RF Coprocessor)

| GPIO | Direction / Bus | Function | Status | Notes |
|---|---|---|---|---|
| **1** | Digital In | `PIN_CC1101_GDO2` | Occupied | CC1101 RX data out (`ook_decode` / RMT) |
| **2** | `SPI3` `CS` (Output) | `PIN_SD_CS` | **NEW (V2)** | microSD Card Chip Select (dedicated `SPI3_HOST`, `4 MHz`) |
| **3** | Digital Out | `PIN_SX1278_RST` | **NEW (V2)** | SX1278 `RESET` (active-low 5 ms pulse at init) |
| **8** | Digital In | `PIN_SX1278_DIO0` | **NEW (V2)** | SX1278 `DIO0` (`RxDone` / `TxDone` interrupt) |
| **9** | Digital Out | `PIN_CC1101_GDO0` | Occupied | CC1101 TX data in (RMT async TX / jam) |
| **10** | `SPI2` `CS` (Output) | `PIN_CC1101_CSN` | Occupied | CC1101 Chip Select |
| **11** | `SPI2` `MOSI` | `SPY_SPI_MOSI` | Shared | Shared by CC1101 and SX1278 |
| **12** | `SPI2` `SCK` | `SPY_SPI_SCK` | Shared | Shared by CC1101 and SX1278 |
| **13** | `SPI2` `MISO` | `SPY_SPI_MISO` | Shared | Shared by CC1101 and SX1278 |
| **39** | `SPI3` `MISO` | `PIN_SD_MISO` | **NEW (V2)** | microSD MISO / DO (dedicated `SPI3_HOST`) |
| **41** | `SPI3` `MOSI` | `PIN_SD_MOSI` | **NEW (V2)** | microSD MOSI / DI (dedicated `SPI3_HOST`) |
| **42** | `SPI3` `SCK` | `PIN_SD_SCK` | **NEW (V2)** | microSD SCK / CLK (dedicated `SPI3_HOST`) |
| **43** | `UART1` `TX` | `PIN_COPROC_TX` | Occupied | Cross-wired to Board 1 `GPIO 44` (`RX`) |
| **44** | `UART1` `RX` | `PIN_COPROC_RX` | Occupied | Cross-wired from Board 1 `GPIO 43` (`TX`) |
| **46** | `SPI2` `CS` (Output) | `PIN_SX1278_NSS` | **NEW (V2)** | SX1278 `NSS` Chip Select (strapping pin — see note below) |

> [!WARNING]
> `GPIO 46` is an ESP32-S3 boot strapping pin (internal weak pull-down). Normal SPI flash boot (`GPIO 0 = 1`) works fine even if SX1278 `NSS` has a pull-up, **but** if `NSS` has a strong external pull-up to 3.3 V it can block manual `BOOT (GPIO 0 = 0)` download mode. Keep `GPIO 46` without a strong external pull-up (rely on the ESP32-S3 driving `NSS` HIGH in `spy_spi_bus_init()`). `GPIO 3` is also a JTAG strapping pin (safe here since USB-Serial/JTAG is default). `GPIO 2` and `GPIO 8` are non-strapping.

---

## 3. Shared `SPI2_HOST` Arbitration Rules (Mandatory)

- **Bus:** `SPI2_HOST` (`MOSI=11`, `SCK=12`, `MISO=13`) on Board 2 (`coproc`) used by `SX1278` (`NSS=46`). `CC1101` was removed; `SX1278` is the sole Sub-GHz radio (`SUB-GHz: PASS`).
- **Dedicated SD Bus:** `SPI3_HOST` (`CS=2`, `MOSI=41`, `SCK=42`, `MISO=39`) isolates the 5 V microSD adapter (`74LVC125A` `MISO`) from `SX1278`.
- **Single Mutex:** Every `sx1278` SPI2 transaction acquires `spy_spi_lock()` / `spy_spi_unlock()`.
- **SD Mount Guard:** `sd_store_mount()` checks `if (subghz_jamming() || s_burst_active) return ESP_ERR_INVALID_STATE;`. Never mount or write microSD during Sub-GHz jamming or RF bursts; mount strictly for capture/export (`EVIDENCE /60`) at `4 MHz` (`<= 20 MHz` limit).

---

## 4. SX1278 LoRa / FSK Module Wiring

| SX1278 Pin | Connect To (Board 2 `coproc`) | Notes |
|---|---|---|
| `VCC` | `3V3` | **3.3 V ONLY** — do not connect to 5 V |
| `GND` | `GND` | Common ground star point |
| `SCK` | `GPIO 12` | Shared SPI2 clock |
| `MISO` | `GPIO 13` | Shared SPI2 MISO |
| `MOSI` | `GPIO 11` | Shared SPI2 MOSI |
| `NSS` | `GPIO 46` | Dedicated CS |
| `RESET` | `GPIO 3` | Active-low hardware reset |
| `DIO0` | `GPIO 8` | Packet / CAD interrupt |
| `ANT` | 433 / 868 MHz SMA | Keep `>= 15 mm` clearance from CC1101 antenna & ESP32-S3 PCB antenna |

---

## 5. microSD Card Slot Wiring

| microSD Pin | Connect To (Board 2 `coproc`) | Notes |
|---|---|---|
| `VCC` | `5V` | 5 V regulated adapter (AMS1117-3.3 + LVC125A on PCB); use `3V3` only for bare 3.3 V slots |
| `GND` | `GND` | Common ground |
| `CS` | `GPIO 2` | Dedicated CS |
| `MOSI` / `DI` | `GPIO 41` | Dedicated SPI3 MOSI |
| `SCK` / `CLK` | `GPIO 42` | Dedicated SPI3 SCK (`<= 20 MHz`, firmware runs `4 MHz`) |
| `MISO` / `DO` | `GPIO 39` | Dedicated SPI3 MISO |

---

## 6. IR Receiver Split & Loopback (`GPIO 3` on Board 1)

- Confirmed **RX-only** into ESP32-S3 `GPIO 3`:
  ```text
  YS-IRTM TXD ──[ 1 kΩ ]──┬──► Board 1 GPIO 3 (RMT RX)
                          └──[ 2 kΩ ]──► GND
  ```
- Maps 5 V TTL from YS-IRTM `TXD` cleanly to `3.33 V` (`5V * 2k / (1k + 2k)`).
- No TX line is connected to `GPIO 3`; M07/M08 IR capture runs without contention.

---

## 7. Power Budget & 470 µF Bulk Capacitor Placement

- **SX1278 +20 dBm PA_BOOST Peak:** Draws **~120 mA** peaks during TX bursts (`RegPaDac = 0x87`).
- **CC1101 +10 dBm Peak:** Draws **~30 mA** during TX/jamming.
- **Capacitor Rule:** Confirm the **470 µF 16 V** bulk electrolytic capacitor is placed **upstream** of the 3.3 V regulator / SX1278 & CC1101 power feed (across the 5 V boost output and GND, plus local 100 nF ceramics at SX1278 `VCC`/`GND`) so +20 dBm PA_BOOST TX peaks do not brown out the ESP32-S3 or microSD rail.

---

## 8. Physical Case Placement & Bench Loopback Jumpers

- **Case Placement:**
  - **SX1278 SMA bulkhead:** Mount on the opposite side / top corner from the CC1101 SMA (`>= 25 mm` separation, orthogonal polarization if possible) to minimize cross-band desensitization.
  - **microSD slot:** Mount along the lower side edge accessible without opening the shell; keep SPI leads `< 60 mm`.
- **Bench Loopback Jumpers (M31 & IR):**
  - **IR Loopback (`M07`/`M08`):** YS-IRTM `TXD -> 1kΩ -> GPIO 3 -> 2kΩ -> GND`, 5 V supply from boost rail.
  - **M31 / Sub-GHz Loopback:** Ensure CC1101 433 MHz whip is attached on `coproc` (never transmit without antenna load).
  - *Attach bench photos of the soldered SX1278, microSD, and IR divider joints before Phase 4 rehearsal.*
