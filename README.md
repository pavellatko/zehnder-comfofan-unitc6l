# Zehnder ComfoFan S — Zigbee Router & RF Bridge (M5Stack Unit C6L)

Wireless **Zigbee Router + 868.4 MHz RF bridge** for **Zehnder ComfoFan S** mechanical ventilation units, built on the **M5Stack Unit C6L** (`ESP32-C6` + `SX1262` + `0.66" OLED` + `WS2812C` + button).

Instead of requiring an external `nRF905` breakout board, this firmware emulates the **nRF905 ShockBurst GFSK + Manchester + CRC-16-CCITT** physical layer directly on the Unit C6L's built-in **Semtech SX1262** transceiver, while running a mains-powered **Zigbee Router** on the ESP32-C6's native 2.4 GHz IEEE 802.15.4 radio.

---

## Features

- **Native SX1262 → nRF905 RF emulation (`868.4 MHz`)**:
  - 2-GFSK (`BT=0.5`), `100 kbps` on-air chip rate (`50 kbps` Manchester data), `±50 kHz` deviation, `12-bit` TX preamble (`8-bit` RX preamble detector matching nRF905's 10-bit hardware preamble), boosted RX gain.
  - 8-byte hardware SX1262 SyncWord = Manchester-encoded 4-byte nRF905 network address.
  - Software Manchester codec + `CRC-16-CCITT` (`0x1021`, init `0xFFFF`).
  - Full zero-remote **Pairing** (`0x0C → 0x06 → 0x04 → 0x0B`) with NVS persistence.
  - Bidirectional control (`CMD 0x01 SetVoltage 0–100%`, `CMD 0x03 SetTimer`) and live status readout from ComfoFan S (`CMD 0x07` actual speed `%`).
- **Zigbee Router (`ZIGBEE_MODE_ZCZR`)** — acts as a mains-powered Zigbee mesh repeater (up to 10 children) for Home Assistant ZHA / Zigbee2MQTT:
  - **EP 1 (`Fan Control`)**: `Auto / Low / Medium / High` (`0% / 30% / 60% / 90%`).
  - **EP 2 (`Binary Output` — `Boost 15m`)**: 15-minute `HIGH` boost timer switch.
  - **EP 3 (`Analog Input` — `Fan Speed %` + `Analog Output` — `Set Speed %`)**: live confirmed fan speed sensor (`0–100%`) and smooth `0–100%` slider.
- **On-device UI & Controls (`64×48` OLED + RGB LED + Buzzer)**:
  - Live status badges (`[ZB]` / `[RF]`), current mode, 4-segment speed bar, and live confirmed `Fan: XX%`.
  - Auto-sleep after **2 minutes** of inactivity to prevent OLED burn-in; first button click wakes the display without changing fan speed.
  - Color-coded WS2812C LED (`AUTO` cyan, `LOW` green, `MED` yellow, `HIGH/BOOST` orange-red, `PAIRING` blinking purple).

---

## Hardware Required & Connections

1. **M5Stack Unit C6L** (Model U202 — ESP32-C6 + SX1262 + 0.66" OLED + external 2.4 GHz & 868 MHz RP-SMA antennas), powered via **USB-C (5V)**.
2. **Zehnder ComfoFan S** with the **original Zehnder RF receiver PCB** plugged into the RF header on the ComfoFan S main board (power off the unit before installing).
   - **DIP-switch 5 on ComfoFan S:** if combining RF control with 0–10V / demand-controlled sensors, set **DIP-switch 5** on the ComfoFan S main board to **ON** per the Zehnder installation manual.

> **Important:** Always attach both RP-SMA antennas (especially the **868 MHz** antenna) before powering on the Unit C6L.

### M5Stack Unit C6L Internal Pinout (ESP32-C6 + PI4IOE5V6408)

The SX1262 transceiver and 0.66" SSD1306 OLED share `SPI2`, while RF front-end control lines are driven via the onboard `PI4IOE5V6408` I2C IO expander (`0x43`, SDA `GPIO 10`, SCL `GPIO 8`):

| Signal | Pin | Notes |
| :--- | :--- | :--- |
| **SPI SCK / MOSI / MISO** | `GPIO 20 / 21 / 22` | Shared SPI2 bus (SX1262 + SSD1306 OLED) |
| **SX1262 CS / DIO1 / BUSY** | `GPIO 23 / 7 / 19` | Radio chip select, IRQ, busy |
| **OLED CS / DC / RST** | `GPIO 6 / 18 / 15` | Display control lines |
| **RGB LED / Buzzer** | `GPIO 2 / 11` | WS2812C status LED & passive buzzer |
| **Grove Port (HY2.0-4P)** | `GPIO 4 / 5` (+ `5V`, `GND`) | Free for external I2C sensors (e.g., CO2) |
| **IOE P0** | `PI4IOE5V6408 P0` | Front physical user button (`BtnA`) |
| **IOE P5 (`SX_LNA_EN`)** | `PI4IOE5V6408 P5` | **Must be `HIGH`** — enables external RX LNA (critical for 868 MHz receive range) |
| **IOE P6 (`SX_ANT_SW`)** | `PI4IOE5V6408 P6` | **Must be `HIGH`** — powers the RF antenna switch |
| **IOE P7 (`SX_NRST`)** | `PI4IOE5V6408 P7` | SX1262 hardware reset (pulse `LOW` → `HIGH`) |

---

## Building & Flashing

Requires [PlatformIO CLI](https://platformio.org/):

```bash
# Build
pio run

# Flash & open Serial Monitor (115200 baud)
pio run -t upload -t monitor
```

### Run Host Unit Tests (nRF905 Codec & Zehnder Framing)

```bash
clang++ -std=c++17 -Wall -Wextra -Werror -Iinclude src/nrf905_codec.cpp test/test_codec.cpp -o /tmp/test_codec && /tmp/test_codec
```

### Web / Wi-Fi OTA Updates (Fast 5-Second On-Demand Flashing)

In normal operation, Wi-Fi is completely off so the ESP32-C6 acts as a dedicated Zigbee Router. To flash a new `.bin` over the air in ~5 seconds:

1. Trigger **Web OTA mode** using any of:
   - **3× button click** on Unit C6L;
   - **Web OTA** switch (EP 4) in Home Assistant;
   - `webota` command in Serial Monitor.
2. Unit C6L pauses Zigbee and connects to your saved home Wi-Fi (if configured via `wifi <ssid> <pass>` or the web UI), or starts its own SoftAP **`ComfoFan-OTA`** (password `comfofan`, IP `http://192.168.4.1/`).
3. Open the IP shown on the OLED in a browser, upload `.pio/build/m5stack-unitc6l/firmware.bin` (or run `curl -F "firmware=@.pio/build/m5stack-unitc6l/firmware.bin" http://<IP>/update`), and Unit C6L reboots straight back into pure Zigbee mode.
4. Auto-exits and reboots back to Zigbee after 5 minutes (or on 1 button click).

### Zigbee OTA Updates (Home Assistant ZHA)

The firmware includes a **Zigbee OTA Client** on Endpoint 1 (`Manufacturer: 0x1001`, `Image Type: 0x1042`). To build a `.zigbee` OTA update image:

1. Bump `OTA_UPGRADE_RUNNING_FILE_VERSION` in [include/zigbee_bridge.h](include/zigbee_bridge.h) (e.g., `0x01000100` → `0x01000200`).
2. Build and package the `.zigbee` file:
   ```bash
   pio run
   python3 scripts/make_ota.py
   ```
3. Copy the generated `.pio/build/m5stack-unitc6l/1001-1042-*-comfofan-c6l.zigbee` file to Home Assistant's `/config/zigpy_ota/` directory and reload ZHA.

---

## Setup & Pairing

### 1. Pair with Zehnder ComfoFan S (868.4 MHz RF)
1. Power-cycle your ComfoFan S (unplug / switch off breaker for 5–10 seconds, then turn back on) — this opens its 10-minute RF pairing window.
2. Bring the Unit C6L near the ventilation unit (~0.5–1 m).
3. **Hold the front button for 2 seconds** until the OLED shows `REL=PAIR`, then release *(or type `pair` in Serial Monitor)*.
4. Once paired, the OLED displays `[RF]` and saves `network_id` and `main_unit_id` to NVS flash.

### 2. Join Zigbee Network (Home Assistant ZHA / Zigbee2MQTT)
1. Enable **Permit Join** on your Zigbee coordinator.
2. Unit C6L joins automatically as a **Router** (`ZehnderDIY / ComfoFan-S-C6L`), and `[ZB]` appears on the OLED.
3. To re-join a new Zigbee network without losing RF pairing, **hold the button for 6 seconds** (`ZB RESET!`) or run `zbreset` in Serial Monitor.

---

## Button Controls & Serial CLI

### Button Gestures
| Gesture | Action |
| :--- | :--- |
| **1× click** | Cycle speed: `AUTO (0%) → LOW (30%) → MED (60%) → HIGH (90%)` |
| **2× click** | Start **Boost 15 min** (`HIGH` timer) |
| **Hold 2 s** (release on `REL=PAIR`) | Start / stop RF pairing with ComfoFan S |
| **Hold 6 s** (`ZB RESET!`) | Factory reset Zigbee NVRAM *(preserves RF pairing)* |

### Serial CLI (`115200` baud)
- `status` — show Zigbee, RF pairing, frequency, actual `%`, and RSSI
- `pair` — enter 60 s RF pairing window (`0xA55A5AA5`)
- `speed <0..4>` — `0=AUTO (0%)`, `1=LOW (30%)`, `2=MED (60%)`, `3=HIGH (90%)`, `4=MAX (100%)`
- `volt <0..100>` — set exact fan percentage (`0–100%`)
- `timer <1..120>` — start `HIGH` boost timer for N minutes
- `freq <mhz>` — tune RF frequency (default `868.400`)
- `setnet <hex8> [main_id_hex]` — manually configure `network_id` and `main_unit_id`
- `reset` — clear saved RF pairing
- `zbreset` — factory reset Zigbee and reboot

---

## Project Structure

```text
├── platformio.ini          # pioarduino ESP32-C6 + Zigbee Router (ZIGBEE_MODE_ZCZR)
├── partitions.csv          # Custom partition table with zb_storage & zb_fct
├── include/
│   ├── nrf905_codec.h      # Pure C++ Manchester + CRC-16-CCITT + SyncWord codec
│   ├── zehnder_rf.h        # Zehnder RF protocol & SX1262 GFSK driver
│   ├── zigbee_bridge.h     # Zigbee Router (EP1 Fan, EP2 Boost, EP3 Speed %)
│   └── ui_display.h        # 64×48 OLED UI, WS2812C LED & buzzer feedback
├── src/
│   ├── main.cpp            # Main loop, button gestures & Serial CLI
│   ├── nrf905_codec.cpp
│   ├── zehnder_rf.cpp
│   ├── zigbee_bridge.cpp
│   └── ui_display.cpp
└── test/
    └── test_codec.cpp      # Native host unit tests (9 test cases)
```

## Credits & References

### Hardware
- [M5Stack Unit C6L Documentation](https://docs.m5stack.com/en/unit/Unit%20C6L) — ESP32-C6 + Semtech SX1262 + PI4IOE5V6408 + 0.66" OLED
- [Zehnder ComfoFan S](https://www.zehnder.nl/) — mechanical ventilation unit with 868 MHz RF receiver PCB

### Libraries & Platform
- [pioarduino / platform-espressif32](https://github.com/pioarduino/platform-espressif32) — PlatformIO Espressif 32 platform with Arduino-ESP32 & Zigbee stack
- [RadioLib](https://github.com/jgromes/RadioLib) — SX1262 GFSK radio driver
- [M5Unified](https://github.com/m5stack/M5Unified) & [M5GFX](https://github.com/m5stack/M5GFX) — display, button, buzzer, and I2C IO expander support

### Protocol References
- [eelcohn/ZehnderComfoair](https://github.com/eelcohn/ZehnderComfoair) — Zehnder / StorkAir nRF905 868 MHz RF protocol reverse-engineering
- [srslynow/esphome-zehnder](https://github.com/srslynow/esphome-zehnder) — ESPHome Zehnder RF integration reference

## License

MIT — see [LICENSE](LICENSE).
