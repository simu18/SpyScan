# SpyScan V2 — TSCM Hardware Wiring Specification (`WIRING-V2.md`)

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
| **2** | `SPI3` `CS` (Output) | `PIN_SD_CS` | V2 Dedicated | microSD Card Chip Select (`SPI3_HOST`, `4 MHz`) |
| **3** | Digital Out | `PIN_SX1278_RST` | V2 Dedicated | SX1278 `RESET` (active-low 5 ms pulse at init) |
| **8** | Digital In | `PIN_SX1278_DIO0` | V2 Dedicated | SX1278 `DIO0` (`RxDone` / `TxDone` interrupt) |
| **11** | `SPI2` `MOSI` | `SPY_SPI_MOSI` | V2 Dedicated | SX1278 SPI2 MOSI |
| **12** | `SPI2` `SCK` | `SPY_SPI_SCK` | V2 Dedicated | SX1278 SPI2 SCK |
| **13** | `SPI2` `MISO` | `SPY_SPI_MISO` | V2 Dedicated | SX1278 SPI2 MISO |
| **39** | `SPI3` `MISO` | `PIN_SD_MISO` | V2 Dedicated | microSD MISO / DO (`SPI3_HOST`) |
| **41** | `SPI3` `MOSI` | `PIN_SD_MOSI` | V2 Dedicated | microSD MOSI / DI (`SPI3_HOST`) |
| **42** | `SPI3` `SCK` | `PIN_SD_SCK` | V2 Dedicated | microSD SCK / CLK (`SPI3_HOST`) |
| **43** | `UART1` `TX` | `PIN_COPROC_TX` | Occupied | Cross-wired to Board 1 `GPIO 44` (`RX`) |
| **44** | `UART1` `RX` | `PIN_COPROC_RX` | Occupied | Cross-wired from Board 1 `GPIO 43` (`TX`) |
| **46** | `SPI2` `CS` (Output) | `PIN_SX1278_NSS` | V2 Dedicated | SX1278 `NSS` Chip Select (strapping pin — see note below) |

> [!WARNING]
> `GPIO 46` is an ESP32-S3 boot strapping pin (internal weak pull-down). Normal SPI flash boot (`GPIO 0 = 1`) works fine even if SX1278 `NSS` has a pull-up, **but** if `NSS` has a strong external pull-up to 3.3 V it can block manual `BOOT (GPIO 0 = 0)` download mode. Keep `GPIO 46` without a strong external pull-up (rely on the ESP32-S3 driving `NSS` HIGH in `spy_spi_bus_init()`). `GPIO 3` is also a JTAG strapping pin (safe here since USB-Serial/JTAG is default). `GPIO 2` and `GPIO 8` are non-strapping.

---

## 3. SPI Bus Isolation & Arbitration Rules

- **Radio Bus (`SPI2_HOST`):** `MOSI=11`, `SCK=12`, `MISO=13` on Board 2 (`coproc`) dedicated to `SX1278` (`NSS=46`). `SX1278` is the sole Sub-GHz transceiver (`SUB-GHz: PASS`, `433.0–434.9 MHz` waterfall & OOK monitoring).
- **Dedicated Storage Bus (`SPI3_HOST`):** `CS=2`, `MOSI=41`, `SCK=42`, `MISO=39` isolates the 5 V microSD adapter (`74LVC125A` `MISO`) from `SX1278`.
- **Single Mutex:** Every `sx1278` SPI2 transaction acquires `spy_spi_lock()` / `spy_spi_unlock()`.
- **SD Mount Guard:** Never mount or write microSD concurrently with high-current Sub-GHz RF bursts; mount strictly for evidence capture/export (`EVIDENCE /60`) at `4 MHz` (`<= 20 MHz` limit).

---

## 4. SX1278 LoRa / FSK Module Wiring

| SX1278 Pin | Connect To (Board 2 `coproc`) | Notes |
|---|---|---|
| `VCC` | `3V3` | **3.3 V ONLY** — do not connect to 5 V |
| `GND` | `GND` | Common ground star point |
| `SCK` | `GPIO 12` | SPI2 clock |
| `MISO` | `GPIO 13` | SPI2 MISO |
| `MOSI` | `GPIO 11` | SPI2 MOSI |
| `NSS` | `GPIO 46` | Dedicated CS |
| `RESET` | `GPIO 3` | Active-low hardware reset |
| `DIO0` | `GPIO 8` | Packet / CAD interrupt |
| `ANT` | 433 / 868 MHz SMA | Keep `>= 15 mm` clearance from ESP32-S3 PCB antenna |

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

- **SX1278 Peak Current:** Draws **~120 mA** during active RF bursts (`RegPaDac = 0x87`).
- **Capacitor Rule:** Place a **470 µF 16 V** bulk electrolytic capacitor **upstream** across the 5 V boost output and GND (plus local 100 nF ceramic decoupling at `SX1278` `VCC`/`GND`) so RF and camera/LED peaks do not brown out the `ESP32-S3` or microSD rail.

---

## 8. Physical Case Placement & Bench Loopback Notes

- **Case Placement:**
  - **SX1278 SMA bulkhead:** Mount away from the ESP32-S3 PCB Wi-Fi/BLE antennas to minimize cross-band desensitization.
  - **microSD slot:** Mount along the lower side edge accessible without opening the shell; keep `SPI3` leads `< 60 mm`.
- **Bench Loopback Notes (`SX1278` & IR):**
  - **IR Loopback (`M07`/`M08`):** YS-IRTM `TXD -> 1kΩ -> GPIO 3 -> 2kΩ -> GND`, 5 V supply from boost rail.
  - **Sub-GHz (`M31`):** Ensure the `433 MHz` whip antenna is attached to the `SX1278` SMA connector before any RF test.
