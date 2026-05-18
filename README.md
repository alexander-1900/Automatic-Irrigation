# 🌱 Smart IoT Irrigation System
### ESP32 WROOM + Telegram Bot — Soil-Moisture-Driven Automatic Plant Watering

![Platform](https://img.shields.io/badge/platform-ESP32-blue)
![Language](https://img.shields.io/badge/language-Arduino%20C%2B%2B-orange)
![License](https://img.shields.io/badge/license-MIT-green)
![Status](https://img.shields.io/badge/status-active-brightgreen)

A fully automated irrigation system that reads **real soil moisture** to decide when to water — not a fixed timer. Controlled and monitored remotely through a **Telegram bot** from any phone, with no app install required.

---

## ✨ Features

- 🌡️ **Real-time soil moisture** reading every 2 seconds (averaged ADC for noise reduction)
- 🌿 **Multiple vegetable profiles** — each with custom watering cycle, rest days, pump duration, and moisture thresholds
- 🤖 **Full Telegram bot control** — add, remove, activate vegetables and monitor the system from anywhere
- 💧 **Smart skip logic** — if soil is already moist on a watering day, pump is skipped automatically
- 🛑 **Non-blocking pump state machine** — bot stays responsive during watering; `/pumpoff` works mid-run
- ⏱️ **Hard safety timeout** — 2-minute absolute pump cutoff in case of sensor failure
- ⚠️ **Rest-day critical alerts** — notifies you if soil drops dangerously low on non-watering days
- 🔋 **NVS flash persistence** — vegetable profiles and active session survive power cuts and reboots
- 🪣 **Tank level sensor support** — optional, enable with a single flag when wired
- 🕐 **Timestamped messages** — every alert shows when it happened

---

## 🛒 Hardware

| Component | Details |
|---|---|
| **Microcontroller** | ESP32 WROOM-32 |
| **Soil sensor** | Resistive moisture sensor — AO → GPIO34 |
| **Relay module** | SRD-05VDC-SL-C (Songle 10A 250VAC) — GPIO26 |
| **Water pump** | 5V DC pump — through relay COM and NO |
| **Tank sensor** *(optional)* | S/+/− water level sensor — GPIO32 / GPIO27 / GND |
| **Power** | USB 5V via ESP32 VIN pin |

> ⚠️ **Important:** Use only **ADC1 pins (32–39)** for analog sensors. ADC2 pins (25, 26, 27…) are disabled by the WiFi driver and always return wrong values.

---

## 🔌 Wiring

### Soil Sensor
```
Sensor VCC  →  ESP32 3.3V
Sensor GND  →  ESP32 GND
Sensor AO   →  ESP32 GPIO34  (ADC1 — works with WiFi)
```

### Relay Module
```
Relay +  →  ESP32 VIN  (5V from USB)
Relay -  →  ESP32 GND
Relay S  →  ESP32 GPIO26

Relay COM  →  Pump (+) red wire
Relay NO   →  ESP32 VIN  (5V)
Pump (-)   →  ESP32 GND  (black wire)
```

### Tank Sensor *(optional)*
```
Sensor +  →  ESP32 GPIO27  (pulsed power — prevents corrosion)
Sensor -  →  ESP32 GND
Sensor S  →  ESP32 GPIO32  (ADC1)
```

---

## ⚙️ Setup

### 1. Arduino IDE Board Setup
- **File → Preferences → Additional Board Manager URLs:**
  ```
  https://raw.githubusercontent.com/espressif/arduino-esp32/gh-pages/package_esp32_index.json
  ```
- **Tools → Board Manager** → search `esp32` → install **esp32 by Espressif Systems**
- **Tools → Board → ESP32 Dev Module**

### 2. Install Libraries
Search and install via **Sketch → Include Library → Manage Libraries:**
- `UniversalTelegramBot` by Brian Lough
- `ArduinoJson` by Benoit Blanchon

### 3. Configure the Code
Open `smart_irrigation.ino` and fill in your credentials at the top:
```cpp
#define BOT_TOKEN   "YOUR_BOT_TOKEN"    // get from @BotFather on Telegram
#define CHAT_ID     "YOUR_CHAT_ID"      // get from @userinfobot on Telegram
#define WIFI_SSID   "YOUR_WIFI_SSID"
#define WIFI_PASS   "YOUR_WIFI_PASSWORD"
#define UTC_OFFSET  3600                // seconds — change for your timezone
```

### 4. Calibrate the Soil Sensor
Run the test sketch first (see `test/soil_pump_test.ino`) to find your sensor's dry and wet raw ADC values, then update:
```cpp
#define DRY_RAW  4095   // your sensor's raw value in dry soil
#define WET_RAW  1530   // your sensor's raw value in wet soil
```

### 5. Enable Tank Sensor *(when ready)*
```cpp
#define TANK_ENABLED true   // flip this when sensor is wired
```

---

## 📱 Telegram Bot Commands

| Command | Description |
|---|---|
| `/start` | Show all commands and vegetable list |
| `/addveg` | Add or update a vegetable profile |
| `/listveg` | List all saved vegetables |
| `/delveg name` | Delete a vegetable profile |
| `/info` | Full system status (soil, tank, cycle, pump) |
| `/moisture` | Quick soil moisture reading |
| `/tank` | Water tank level |
| `/water` | Force watering now |
| `/pumpoff` | Emergency pump stop (keeps session active) |
| `/stop` | Stop pump and clear irrigation session |

### Adding a Vegetable
```
/addveg name water_days rest_days pump_sec min_moisture max_moisture critical_min

Example:
/addveg potato 3 2 30 40 70 20
         ↑     ↑ ↑ ↑  ↑  ↑  ↑
         name  | | |  |  |  └─ alert below 20% on rest days
               | | |  |  └──── stop pump above 70%
               | | |  └─────── start pump below 40%
               | | └────────── max 30s pump per session
               | └──────────── 2 rest days
               └────────────── 3 watering days
```

---

## 🏗️ System Architecture

```
┌─────────────────────────────────────────────────────────┐
│                        ESP32                            │
│                                                         │
│  GPIO34 ←── Soil Sensor (AO)                           │
│  GPIO26 ──→ Relay → Pump                               │
│  GPIO27 ──→ Tank Sensor (+)     [optional]             │
│  GPIO32 ←── Tank Sensor (S)     [optional]             │
│                                                         │
│  WiFi ──→ Telegram API (HTTPS) ──→ Your Phone          │
│  NVS Flash ──→ Profiles + Session (survives reboot)    │
└─────────────────────────────────────────────────────────┘
```

---

## 🔮 Roadmap

- [x] Soil moisture sensor + pump control
- [x] Telegram bot remote control
- [x] Multiple vegetable profiles with NVS persistence
- [x] Non-blocking pump state machine
- [x] Tank level sensor support
- [ ] Capacitive soil sensor upgrade (longer lifespan)
- [ ] Solar panel power supply (off-grid)
- [ ] Weather API integration (skip watering before rain)
- [ ] Multi-zone support (multiple pumps + sensors)
- [ ] Agricultural drone integration for pest detection and precision spraying

---

## 📁 Project Structure

```
smart-irrigation/
├── smart_irrigation.ino   ← main firmware
├── test/
│   └── soil_pump_test.ino ← standalone test sketch (no WiFi)
├── README.md
├── .gitignore
└── LICENSE
```

---

## 📄 License

MIT License — free to use, modify, and distribute.

---

## 🙋 Author

Built as an IoT engineering project.
Feel free to open issues or pull requests!
