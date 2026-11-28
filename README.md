<p align="center">
  <img src="docs/images/nodered_dashboard.png" alt="Node-RED Dashboard" width="800"/>
</p>

<h1 align="center">STM32L475 IoT Telemetry & Node-RED Dashboard</h1>

<p align="center">
  <strong>Local Industrial Networks & IoT Systems (3GE)</strong><br/>
  ENIT - Ecole Nationale d'Ingenieurs de Tunis, Universite de Tunis El Manar
</p>

<p align="center">
  <img src="https://img.shields.io/badge/STM32-L475VG-03234B?style=for-the-badge&logo=stmicroelectronics&logoColor=white"/>
  <img src="https://img.shields.io/badge/ARM-Cortex--M4-0091BD?style=for-the-badge&logo=arm&logoColor=white"/>
  <img src="https://img.shields.io/badge/WiFi-ISM43362-FF6600?style=for-the-badge&logo=wifi&logoColor=white"/>
  <img src="https://img.shields.io/badge/MQTT-v3.1.1-660066?style=for-the-badge&logo=eclipsemosquitto&logoColor=white"/>
  <img src="https://img.shields.io/badge/Node--RED-Dashboard-8F0000?style=for-the-badge&logo=nodered&logoColor=white"/>
  <img src="https://img.shields.io/badge/SQLite-Database-003B57?style=for-the-badge&logo=sqlite&logoColor=white"/>
  <img src="https://img.shields.io/badge/Python-Analytics-3776AB?style=for-the-badge&logo=python&logoColor=white"/>
  <img src="https://img.shields.io/badge/Wireshark-Analysis-1679A7?style=for-the-badge&logo=wireshark&logoColor=white"/>
</p>

---

## Overview

An end-to-end IoT telemetry pipeline built on the **B-L475E-IOT01A Discovery board**. The STM32 firmware reads onboard environmental and inertial sensors, connects to Wi-Fi via a 3-state network state machine with automatic reconnection, and publishes live measurements over MQTT with **Last Will and Testament (LWT)** for connection status monitoring. A **Node-RED** flow subscribes to the broker, renders a real-time dashboard with gauges, charts, and connection status indicators, and logs every sample into a **SQLite** time-series database. Python scripts provide offline statistical analysis, visualization, and network performance metrics.

| Layer | What it does |
|-------|-------------|
| **Edge** - STM32L475 | Reads 6 sensors, joins Wi-Fi, publishes MQTT packets every second with auto-reconnection |
| **Broker** - Mosquitto | Routes 5 topics: `/temperature`, `/humidite`, `/pression`, `/secousse`, `/etat` |
| **Dashboard** - Node-RED | Live gauges, trend charts, historical table, connection status & shake alerts (port `1880/ui`) |
| **Storage** - SQLite | Persistent `measurements` table with local timestamps and index |
| **Analytics** - Python | Matplotlib temporal plots, statistical reports, and network analysis |

---

## Table of Contents

- [System Architecture](#system-architecture)
- [Hardware & Sensors](#hardware--sensors)
- [Firmware Design](#firmware-design)
- [Robustness & Reliability](#robustness--reliability)
- [Node-RED Dashboard](#node-red-dashboard)
- [Network Analysis (Wireshark)](#network-analysis-wireshark)
- [Data Analytics](#data-analytics)
- [Security](#security)
- [Quickstart Guide](#quickstart-guide)
- [Repository Structure](#repository-structure)
- [Documentation](#documentation)
- [Author](#author)

---

## System Architecture

```
+--------------------------------------------------------------+
|  EDGE NODE :  B-L475E-IOT01A   (ARM Cortex-M4 @ 80 MHz)     |
|                                                               |
|  HTS221 (T/H)   LPS22HB (P)   LSM6DSL (Accel/Gyro)          |
|       |  I2C         |  I2C        |  SPI3                   |
|       +------------- + ----------- + ---+                     |
|                   STM32 HAL Firmware                          |
|       50 ms loop :  shake detection  (|a|^2 > 1.5 g)         |
|     1000 ms loop :  T / H / P  -->  MQTT Publish             |
|                          |                                    |
|       3-state FSM :  WIFI_DOWN -> TCP_DOWN -> MQTT_UP         |
|       Auto-reconnect every 5 s  |  IWDG watchdog (~32 s)     |
|       LED2: solid = connected   |  blink = offline            |
|                          |                                    |
|              Inventek ISM43362 Wi-Fi (SPI3)                   |
+--------------------------+------------------------------------+
                           |   802.11 b/g/n
                           v
+--------------------------------------------------------------+
|  LOCAL PC / GATEWAY                                           |
|                                                               |
|  Mosquitto MQTT Broker  (port 1883)                           |
|       |  Topics: /temperature /humidite /pression             |
|       |          /secousse    /etat (LWT: online/offline)      |
|  Node-RED  -->  Dashboard  (gauges + charts + status)         |
|       |         SQLite     (sensors.db, indexed)              |
|       v                                                       |
|  Python Analytics  (plot_sensors.py / analyse_reseau.py)      |
+--------------------------------------------------------------+
```

---

## Hardware & Sensors

**Board:** [B-L475E-IOT01A](https://www.st.com/en/evaluation-tools/b-l475e-iot01a.html) - STM32L475VGT6, 80 MHz, 1 MB Flash, 128 KB SRAM.

| Sensor | Measures | Interface | Key Specs |
|--------|----------|-----------|-----------|
| **HTS221** | Temperature + Humidity | I2C2 | -40 to +120 C, 0-100 % rH |
| **LPS22HB** | Barometric pressure | I2C2 | 260-1260 hPa, 0.05 hPa RMS |
| **LSM6DSL** | 3-axis Accel + 3-axis Gyro | SPI3 | +/-2/4/8/16 g, +/-125-2000 dps |
| **LIS3MDL** | 3-axis Magnetometer | I2C2 | +/-4 to +/-16 gauss |
| **ISM43362** | Wi-Fi 802.11 b/g/n | SPI3 | Integrated TCP/IP, AT commands |

---

## Firmware Design

Developed in **C** with **STM32CubeIDE** using the HAL and BSP libraries.

### Dual-Rate Loop

The main loop runs two concurrent tasks at different rates without an RTOS, timed with `HAL_GetTick()` for precise cadence:

| Rate | Period | Task |
|------|--------|------|
| **Fast** | 50 ms (20 Hz) | Read accelerometer, compute magnitude, publish shake event on `/secousse` if > 1.5 g |
| **Slow** | 1000 ms (1 Hz) | Read T / H / P sensors, format and publish 3 MQTT messages |

```c
// --- Exact 1-second cadence using HAL_GetTick() ---
uint32_t now = HAL_GetTick();
if (now - last_sensor_tick >= SENSOR_PERIOD_MS) {
    last_sensor_tick += SENSOR_PERIOD_MS;   // no drift
    float temp  = BSP_TSENSOR_ReadTemp();
    float hum   = BSP_HSENSOR_ReadHumidity();
    float press = BSP_PSENSOR_ReadPressure();
    MQTT_Publish(TOPIC_TEMPERATURE, temp_str);
    MQTT_Publish(TOPIC_HUMIDITE,    hum_str);
    MQTT_Publish(TOPIC_PRESSION,    press_str);
}
```

### Wi-Fi Connection

The Inventek ISM43362 module is driven over SPI3 through the `es_wifi` driver:

1. **Initialize** module - read firmware version and MAC address
2. **Scan** available access points (SSID, RSSI, encryption, channel)
3. **Join** network with 3-attempt retry logic
4. **DHCP** - obtain IP, ping the default gateway with RTT measurement
5. **Socket** - open TCP connection to Mosquitto broker (`BROKER_IP:BROKER_PORT` from `wifi_credentials.h`)

<p align="center">
  <img src="docs/images/serial_startup.png" alt="Serial Console - Startup" width="700"/>
</p>
<p align="center"><em>Serial console: Wi-Fi scan, connection, DHCP, gateway ping, MQTT CONNECT</em></p>

### Lightweight MQTT Client

Instead of a full MQTT library, the firmware builds raw binary packets byte-by-byte:

| Packet | Size | Contents |
|--------|------|----------|
| **CONNECT** | 39 bytes | Protocol MQTT v4, flags `0x26` (Will Retain + Will Flag + Clean Session), KeepAlive 60 s, Client ID `stm32l475`, Will Topic `/etat`, Will Message `offline` |
| **PUBLISH** | Variable | Topic + ASCII payload, QoS 0, via `WIFI_SendData()` |
| **PINGREQ** | 2 bytes | Sent every 60 s to maintain the connection |

### MQTT Topics

| Topic | Direction | Payload | Retain | Frequency |
|-------|-----------|---------|--------|-----------|
| `/temperature` | Board -> Broker | `28.81` (°C) | No | 1 Hz |
| `/humidite` | Board -> Broker | `64.3` (% rH) | No | 1 Hz |
| `/pression` | Board -> Broker | `1018.52` (hPa) | No | 1 Hz |
| `/secousse` | Board -> Broker | `1847` (mg) | No | On event (max 1/s) |
| `/etat` | Board -> Broker | `online` | Yes | On connect |
| `/etat` | Broker (LWT) | `offline` | Yes | On disconnect (after 1.5 x KeepAlive) |

---

## Robustness & Reliability

<p align="center">
  <img src="docs/images/robustness_reconnect.png" alt="Auto-Reconnection" width="700"/>
</p>
<p align="center"><em>Serial console: automatic reconnection after broker restart (~6 s recovery)</em></p>

### 3-State Network FSM

The firmware implements a state machine that handles all failure scenarios:

```
  NET_WIFI_DOWN ──(WIFI_Connect)──> NET_TCP_DOWN ──(TCP+CONNACK)──> NET_MQTT_UP
       ^                                 |                              |
       |                                 |  3 consecutive TCP failures  |  TCP error
       +─────── WiFi reassociate ────────+                              |  or timeout
                                         ^                              |
                                         +────── retry in 5 s ─────────+
```

- **Automatic reconnection** every 5 seconds after any network failure
- **Wi-Fi reassociation** after 3 consecutive TCP failures (full link reset)
- All `WIFI_SendData()` / `WIFI_OpenClientConnection()` return codes are checked

### Additional Safety Features

| Feature | Implementation | Purpose |
|---------|---------------|---------|
| **Last Will (LWT)** | CONNECT flags `0x26`, Will Topic `/etat`, Will Message `offline` | Dashboard shows board status in real-time |
| **IWDG Watchdog** | Prescaler 256, reload 4095 (~32 s timeout) | Resets board if firmware hangs |
| **LED2 Indicator** | Solid = MQTT connected, 2 Hz blink = offline | Visual connection feedback |
| **PINGREQ** | Sent every KeepAlive interval (60 s) | Maintains MQTT session |
| **`online` Retain** | Published with Retain flag on each CONNECT | New dashboard subscribers see current status |

<p align="center">
  <img src="docs/images/robustness_lwt.png" alt="Last Will Testament" width="700"/>
</p>
<p align="center"><em>Dashboard: board status changes to "Disconnected" after unplugging (Last Will)</em></p>

<p align="center">
  <img src="docs/images/robustness_shake.png" alt="Shake Detection" width="700"/>
</p>
<p align="center"><em>Dashboard: shake alert triggered by physical vibration of the board</em></p>

---

## Node-RED Dashboard

<p align="center">
  <img src="docs/images/nodered_flow_architecture.png" alt="Node-RED Flow Architecture" width="800"/>
</p>
<p align="center"><em>Complete Node-RED flow: MQTT subscription, data merge, gauges, charts, SQLite, status & alerts</em></p>

The flow (`node-red/flows.json`) implements four dashboard groups:

| Group | Widgets | Description |
|-------|---------|-------------|
| **Courbes temps réel** | `ui_chart` x 3 | Trend line charts for T / H / P |
| **Valeurs instantanées** | `ui_gauge` x 3 | Circular gauges with live values |
| **Historique base SQLite** | `ui_template` | HTML table of last 50 records, auto-refreshed every 30 s |
| **État de la carte** | `ui_text` + `ui_template` | Connection status (online/offline via LWT) + shake alerts |

### SQLite Schema

```sql
CREATE TABLE IF NOT EXISTS measurements (
    id          INTEGER PRIMARY KEY AUTOINCREMENT,
    timestamp   TEXT NOT NULL DEFAULT (datetime('now','localtime')),
    temperature REAL,
    humidite    REAL,
    pression    REAL
);
CREATE INDEX IF NOT EXISTS idx_measurements_ts ON measurements(timestamp);
```

Timestamps are stored in **local time** (`datetime('now','localtime')`).

---

## Network Analysis (Wireshark)

Detailed protocol analysis was performed using Wireshark captures.

### Protocol Overhead

Example: PUBLISH `/temperature` = `28.81` (5 bytes of useful data):

| Layer | Header Size | Cumulative |
|-------|-------------|------------|
| Useful payload | — | 5 bytes |
| MQTT (fixed header 2 + topic length 2 + topic 12) | 16 bytes | 21 bytes |
| TCP (no options) | 20 bytes | 41 bytes |
| IPv4 | 20 bytes | 61 bytes |
| Ethernet II (as seen by Wireshark) | 14 bytes | **75 bytes** |

**Ethernet efficiency: 5 / 75 = 6.7%** — TCP/IP headers dominate for small messages.

### Measured Performance

| Metric | Value |
|--------|-------|
| TCP Round-Trip Time (avg) | 22.57 ms |
| TCP Round-Trip Time (max) | 58.66 ms |
| Bidirectional throughput | 2.58 kbit/s |
| Board → PC throughput | 1.76 kbit/s |
| Reconnection delay (after broker restart) | ~6 s |
| Last Will delivery (after board unplug) | ~90 s (1.5 × KeepAlive) |
| End-to-end reception rate | 99.58% (over 8,357 measurements) |

<p align="center">
  <img src="docs/images/wireshark_connect.png" alt="Wireshark CONNECT" width="700"/>
</p>
<p align="center"><em>Wireshark: MQTT CONNECT frame decoded — flags 0x26, Will Topic /etat, Client ID stm32l475</em></p>

<p align="center">
  <img src="docs/images/wireshark_publish.png" alt="Wireshark PUBLISH" width="700"/>
</p>
<p align="center"><em>Wireshark: PUBLISH packets on /temperature, /humidite, /pression every second</em></p>

<p align="center">
  <img src="docs/images/wireshark_reconnexion.png" alt="Wireshark Reconnection" width="700"/>
</p>
<p align="center"><em>Wireshark: TCP RST after broker stop, SYN retries every 5 s, successful reconnection</em></p>

> See [docs/ANALYSE_RESEAU_WIRESHARK.md](docs/ANALYSE_RESEAU_WIRESHARK.md) for the complete Wireshark capture procedure and analysis guide.

---

## Data Analytics

<p align="center">
  <img src="docs/images/sensor_temporal_analysis.png" alt="Sensor Temporal Analysis" width="800"/>
</p>
<p align="center"><em>Multi-axis temporal analysis: temperature, humidity, and pressure recorded from the STM32 node</em></p>

<p align="center">
  <img src="docs/images/network_analysis.png" alt="Network Analysis Results" width="700"/>
</p>
<p align="center"><em>analyse_reseau.py output: session detection, period statistics, reception rate, overhead calculation</em></p>

The `tools/` directory includes Python scripts for offline data exploration:

| Script | Purpose |
|--------|---------|
| `analyse_reseau.py` | Network performance analysis: period stats, reception rate, protocol overhead |
| `plot_sensors.py` | Query SQLite and render 3-panel Matplotlib charts with time filtering |
| `analyse_database.py` | Statistical summary (mean, std, min, max) + phase comparison |
| `check_db.py` | Quick database health check |
| `simulate_stm32.ps1` | Publish fake MQTT telemetry to test without hardware |

### Sample Results

| Parameter | Mean | Min | Max | Std Dev |
|-----------|------|-----|-----|---------|
| Temperature (C) | 27.65 | 26.10 | 29.80 | +/- 0.62 |
| Humidity (% rH) | 64.80 | 58.20 | 71.40 | +/- 2.15 |
| Pressure (hPa) | 1018.4 | 1014.2 | 1022.1 | +/- 0.94 |

---

## Security

The project includes an optional **authenticated MQTT** configuration:

| Component | File | Description |
|-----------|------|-------------|
| Broker | `tools/mosquitto_auth.conf` | `allow_anonymous false` + `password_file` |
| Firmware | `wifi_credentials.h` | `MQTT_USERNAME` / `MQTT_PASSWORD` macros (uncomment to enable) |
| CONNECT flags | `0xE6` (with auth) vs `0x26` (without) | Username + Password flags added |

> **Note:** MQTT v3.1.1 transmits credentials in **cleartext**. Wireshark captures confirm this. For production use, TLS (port 8883) would be required.

---

## Quickstart Guide

### 1. Start Mosquitto

```bash
mosquitto -c tools/mosquitto.conf -v
```

### 2. Start Node-RED

```bash
npm install node-red-dashboard node-red-node-sqlite
node-red
```

Open `http://localhost:1880`, import `node-red/flows.json`, click **Deploy**, then visit `http://localhost:1880/ui`.

### 3. Flash the STM32

1. Open **STM32CubeIDE** and import `firmware/` as an existing project.
2. Copy `wifi_credentials.example.h` to `wifi_credentials.h` and configure:

```c
#define WIFI_PROFILE  2                       // Select your network profile
#define WIFI_SSID     "Your_Network_SSID"
#define WIFI_PASSWORD "Your_Network_Password"
#define BROKER_IP     {192, 168, 1, 100}      // PC IP from ipconfig
```

3. Build (`Ctrl+B`) and flash via **ST-LINK**.
4. Open a serial terminal at **115200 baud** (8N1) to see logs:

<p align="center">
  <img src="docs/images/serial_telemetry_debug.png" alt="Serial Console Output" width="700"/>
</p>

### 4. Test Without Hardware

Use the included emulator to feed fake data into the full pipeline:

```powershell
cd tools
.\simulate_stm32.ps1 -Count 60 -DelaySec 1
```

Then visualize the captured data:

```bash
python tools/plot_sensors.py --last 30
```

### 5. Autonomous Demo (Mobile Hotspot)

For presentations without a fixed network, use a smartphone as a Wi-Fi access point:

1. Enable mobile hotspot on your phone (2.4 GHz band required).
2. Connect the PC to the hotspot, note the PC's IP (`ipconfig`).
3. Set `WIFI_PROFILE 3` and update `BROKER_IP` in `wifi_credentials.h`.
4. Flash and monitor via serial console.

<p align="center">
  <img src="docs/images/hotspot_demo.png" alt="Hotspot Demo" width="700"/>
</p>
<p align="center"><em>Serial console: board connected via smartphone hotspot</em></p>

> See [docs/SMARTPHONE_HOTSPOT_GUIDE.md](docs/SMARTPHONE_HOTSPOT_GUIDE.md) for the complete procedure.

---

## Repository Structure

```
stm32l475-iot-nodered/
|-- README.md
|-- LICENSE
|-- .gitignore
|-- docs/
|   |-- ARCHITECTURE_ET_SQLITE.md      System architecture & SQLite details
|   |-- SMARTPHONE_HOTSPOT_GUIDE.md    Autonomous mobile hotspot demo guide
|   |-- ANALYSE_RESEAU_WIRESHARK.md    Wireshark capture & analysis procedure
|   +-- images/                        Screenshots and analysis graphs
|       |-- nodered_dashboard.png          Dashboard with gauges and charts
|       |-- nodered_flow_architecture.png  Complete Node-RED flow
|       |-- serial_startup.png             Board startup and Wi-Fi connection
|       |-- serial_telemetry_debug.png     Telemetry publication console
|       |-- robustness_reconnect.png       Auto-reconnection after broker loss
|       |-- robustness_lwt.png             Last Will disconnection status
|       |-- robustness_shake.png           Shake detection alert
|       |-- hotspot_demo.png               Smartphone hotspot demo
|       |-- wireshark_connect.png          MQTT CONNECT frame analysis
|       |-- wireshark_publish.png          PUBLISH packets capture
|       |-- wireshark_reconnexion.png      TCP reconnection sequence
|       |-- network_analysis.png           Python network analysis output
|       |-- sensor_temporal_analysis.png   Matplotlib temporal plots
|       +-- simulator_testing.png          Simulator test results
|-- firmware/
|   |-- Core/
|   |   |-- Inc/                   Headers (main.h, wifi_credentials.example.h)
|   |   |-- Src/                   Source (main.c = core firmware)
|   |   +-- Startup/               Startup assembly
|   |-- Drivers/
|   |   |-- BSP/                   Board support (HTS221, LPS22HB, LSM6DSL, LIS3MDL)
|   |   +-- WiFi/                  Inventek ISM43362 driver
|   |-- RL.ioc                     STM32CubeMX pin configuration
|   +-- STM32L475VGTX_FLASH.ld    Linker script
|-- node-red/
|   +-- flows.json                 Importable Node-RED flow
+-- tools/
    |-- requirements.txt           Python dependencies
    |-- mosquitto.conf             Broker configuration (anonymous)
    |-- mosquitto_auth.conf        Broker configuration (authenticated)
    |-- simulate_stm32.ps1        MQTT telemetry emulator
    |-- analyse_reseau.py         Network performance analysis
    |-- plot_sensors.py           SQLite viewer + Matplotlib plots
    |-- analyse_database.py       Statistical analysis (Pandas)
    |-- check_db.py               Database health check
    +-- sample_measurements.csv   Real captured dataset (8,357 records)
```

> **Security Notice:** `wifi_credentials.h` (containing real passwords) is excluded by `.gitignore`. Only the sanitized template `wifi_credentials.example.h` is committed.

---

## Documentation

| Document | Description |
|----------|-------------|
| [Architecture & SQLite](docs/ARCHITECTURE_ET_SQLITE.md) | System architecture, MQTT topics, SQLite schema, Node-RED pipeline |
| [Smartphone Hotspot Guide](docs/SMARTPHONE_HOTSPOT_GUIDE.md) | Step-by-step autonomous demo setup |
| [Wireshark Analysis](docs/ANALYSE_RESEAU_WIRESHARK.md) | Network capture procedure, protocol overhead, performance metrics |

---

## Author

**Eya Badri**
- Engineering student - Genie Electrique (3GE)
- **Ecole Nationale d'Ingenieurs de Tunis (ENIT)** - Universite de Tunis El Manar
- Email: [eya.badri@etudiant-enit.utm.tn](mailto:eya.badri@etudiant-enit.utm.tn)
- GitHub: [github.com/eyabadri](https://github.com/eyabadri)

---

## License

Released under the **MIT License (Modified for Showcase)**. See [LICENSE](LICENSE).

(c) 2026 Eya Badri - All Rights Reserved.
