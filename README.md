# Catalyst — Electricity Consumption Tracker

ESP32 Arduino firmware that measures household electricity consumption, estimates cost in Philippine pesos (₱), and shows live and historical usage on an OLED display, a local web portal, and (on physical hardware) a BLE companion link.

## Features

- **Sensing & DSP** (`SensorsDSP`) — voltage/current sampling via MCP3208 ADC, RMS / real / reactive power calculation, calibration (voltage, current, phase) over Serial (`CAL:*` commands)
- **Billing** (`Billing`, `CatalystBilling.h`) — kWh accumulation, daily/billing-cycle cost at a configurable ₱/kWh rate (default ₱12.00), billing day aligned to day 24
- **Storage** (`StorageFS`) — rolling hourly/daily archives on LittleFS, NVS checkpointing every 15 minutes to protect flash endurance
- **Display & input** (`DisplayUI`, `InputControl`) — 128×64 SSD1306 OLED (I2C, `0x3C`), 4×4 matrix keypad, push buttons, RGB status LEDs, 5-minute OLED auto-sleep
- **Local sync** (`LocalSync`) — SoftAP setup portal (`CATALYST-Setup`) and LAN web UI at `http://catalyst.local`, no hardcoded household Wi-Fi credentials
- **BLE sync** (`BleSync`) — telemetry, appliance list, and Wi-Fi provisioning characteristics (disabled by default with `ENABLE_BLE_RADIO 0` for Wokwi, which does not emulate the ESP32 BLE controller — set to 1 for physical hardware)
- **NILM** — non-intrusive load monitoring detects new/removed appliance events from real/reactive power steps (`NILM:SHOW` over Serial)

## Hardware

| Component | Notes |
| --- | --- |
| ESP32 | Main controller |
| MCP3208 | 12-bit SPI ADC (`mcp3208.chip.c` is the Wokwi custom chip) |
| SSD1306 OLED | 128×64 over I2C (GPIO 21/22) |
| 4×4 keypad + buttons | See pin map in `Config.h` |

Pin definitions and tuning constants (sampling, calibration defaults, billing defaults, retention limits) live in `Config.h`.

## Libraries

- Adafruit GFX Library
- Adafruit SSD1306

See `libraries.txt`.

## Simulation

Wokwi project: https://wokwi.com/projects/483019723110052865 (`diagram.json`, `partitions.csv`, and `mcp3208.chip.*` are the Wokwi simulation files).

## Getting started

1. Clone this repo and open `sketch.ino` in the Arduino IDE with ESP32 board support installed, or open the Wokwi project above.
2. Install the libraries listed in `libraries.txt`.
3. Set `ENABLE_BLE_RADIO` in `Config.h` to `1` when flashing physical hardware (leave `0` for Wokwi).
4. Flash/upload, then join the `CATALYST-Setup` Wi-Fi network served by the device to provision your household Wi-Fi.

Serial commands (`115200` baud) include `BLE:STATUS`, `BLE:APPS`, `CAL:SHOW`, `CAL:V <V>`, `CAL:I <A>`, `CAL:PHASE AUTO`, `CAL:RESET`, and `NILM:SHOW`.
