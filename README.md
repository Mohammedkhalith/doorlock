# doorlock

# ESP32 eSSL EM Door Lock Controller

An **ESP32-based Smart Electromagnetic (EM) Door Lock & Access Control System** designed for an **eSSL 12V EM Lock**, featuring a 2-channel relay module, physical push-button unlock, limit switch door-position sensing, 12V Red/Green COB indicator LEDs, buzzer alerts, and an optional Wi-Fi + Webcam Face Recognition dashboard.

---

## Project Structure

```text
door lock/
├── doorLock/
│   └── doorlock.ino          # Main standalone 3-state ESP32 Serial/Button controller
├── door_lock/
│   └── door_lock.ino         # Wi-Fi HTTP API version (/open, /close, /status + mDNS)
└── web_app/
    ├── server.py             # Flask backend proxy & face descriptor storage
    ├── start_dashboard.bat   # Windows launcher (opens http://localhost:5000)
    └── templates/
        └── index.html        # Webcam live feed & face detection/recognition UI
```

---

## Hardware Requirements

- **ESP32 DevKit** (ESP32-WROOM-32)
- **eSSL 12V Electromagnetic (EM) Door Lock** (set internal PCB jumper to **12V**)
- **2-Channel 5V Relay Module** (Active-LOW)
- **1N4007 Flyback Diode** (across EM Lock `+` and `-` terminals)
- **Momentary Push Button** (Open / Unlock button)
- **Limit Switch** (`COM` + `NO` for physical door open/close detection)
- **12V Red & Green COB LED Modules**
- **Active DC Buzzer**
- **12V 2A+ DC Power Adapter** (for EM Lock & 12V LEDs) and **5V USB Power** (for ESP32 & relay coils)

---

## ESP32 Pinout & Wiring

| Component | Terminal / Pin | ESP32 GPIO |
|---|---|---|
| **2-Ch Relay (Ch1 — EM Lock)** | `IN1` | `GPIO 25` |
| **2-Ch Relay (Ch2 — 12V LEDs)** | `IN2` | `GPIO 26` |
| **Open Push Button** | Leg 1 ↔ Leg 2 | `GPIO 27` ↔ `GND` |
| **Limit Switch (`COM + NO`)** | `NO` / `COM` | `GPIO 33` / `GND` |
| **Active Buzzer** | `+` / `-` | `GPIO 23` / `GND` |
| **2-Ch Relay Power** | `VCC` / `GND` | `VIN` (5V) / `GND` |

### 12V Relay & Flyback Diode Wiring

```text
[12V Adapter (+)] ---+---> [Relay Ch1 COM1] ---> [NO1] --+--> [eSSL EM Lock (+)]
                     |                                   |
                     |                                 [===]  <-- Silver Band (1N4007 Diode)
                     |                                  / \
                     |                                  ---   <-- Black Side
                     |                                   |
                     +---> [Relay Ch2 COM2] -+-> [NO2] --|--> [Red 12V LED (+)]
                                             +-> [NC2] --|--> [Green 12V LED (+)]
                                                         |
[12V Adapter (-)] ---------------------------------------+--> [eSSL EM Lock (-)] + [Red & Green LED (-)]
```

> **Important:** Always connect the **1N4007 diode** in parallel across the EM lock terminals with the **silver band (cathode) on `+12V`** and the **black side (anode) on `- (GND)`** to prevent back-EMF spikes from resetting the ESP32.

---

## Standalone 3-State Controller (`doorLock/doorlock.ino`)

### Behaviour Table

| Condition | EM Lock (`GPIO 25`) | 12V LED (`GPIO 26`) | Buzzer (`GPIO 23`) |
|---|---|---|---|
| **LOCK** (Startup / `LOCK` / Timeout) | Enabled | Red | OFF |
| **UNLOCK** (0–7s, door closed) | Disabled | Green | OFF |
| **UNLOCK, 8th second** (7.0–7.5s) | Disabled | Green | 500 ms beep |
| **UNLOCK, 9th second** (8.0–8.5s) | Disabled | Green | 500 ms beep |
| **UNLOCK, 10th second** (9.0–9.5s) | Disabled | Green | 500 ms beep |
| **Door opens during UNLOCK** (0–10s) | Disabled | Green | OFF |
| **Door still open after 10s** | Enabled | Green | OFF |
| **Door closes after opening** | Enabled | Red | OFF |
| **`DOOR OPEN` command from PC** | Disabled | Red/Green flashing (500 ms) | Beeping (250 ms ON/OFF) |

### PC Serial Monitor Commands (`115200` Baud)

- `LOCK` or `CLOSE` — Enable EM Lock immediately (Red LED ON)
- `UNLOCK` or `OPEN` — Disable EM Lock and start the 10-second timer (Green LED ON)
- `DOOR OPEN` — Trigger the door-open alarm (flashing Red/Green LEDs + continuous buzzer beeps until the door closes or `LOCK` is sent)

The controller also prints `DOOR STATUS: OPEN` / `DOOR STATUS: CLOSE` every `500 ms`.

---

## Optional Wi-Fi & Webcam Face Recognition Dashboard (`door_lock/` + `web_app/`)

1. Open `door_lock/door_lock.ino` and set your **2.4 GHz** Wi-Fi credentials (`WIFI_SSID` and `WIFI_PASSWORD`), then upload to the ESP32.
2. Note the IP address printed in Serial Monitor (`115200` baud) or use `http://doorlock.local`.
3. Install Flask if needed (`pip install flask`), then run `web_app/start_dashboard.bat` (or `python web_app/server.py`).
4. Open `http://localhost:5000` in Chrome/Edge, save your ESP32 URL, start the webcam, and enroll authorized faces (`@vladmandic/face-api`) for automatic door unlocking.
