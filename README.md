# LPG IoT Measurement System — ESP32-S3

[![Platform](https://img.shields.io/badge/platform-ESP32--S3-blue)](https://www.espressif.com/en/products/socs/esp32-s3)
[![Framework](https://img.shields.io/badge/framework-Arduino-teal)](https://github.com/espressif/arduino-esp32)
[![MQTT 5.0](https://img.shields.io/badge/MQTT-5.0-orange)](https://docs.oasis-open.org/mqtt/mqtt/v5.0/mqtt-v5.0.html)
[![Build](https://img.shields.io/badge/PlatformIO-build%20passing-brightgreen)](#installation--build)

---

Firmware for **remote measurement of Liquefied Petroleum Gas (LPG)** in horizontal cylindrical tanks. It estimates the liquid level with an ultrasonic sensor, cross-checks it against pressure and temperature using a joint **2D Extended Kalman Filter (EKF)**, calculates the temperature-compensated volume, mass, and billing-standard gallons (liters corrected to 15 °C), and publishes telemetry over **MQTT 5.0** across **WiFi or 4G cellular (SIM7600)**. It includes **secure OTA with HMAC-SHA256 verification**, **GPS geolocation**, and multi-transport **field provisioning (BLE, WiFi captive portal, and SmartConfig)**. Built on a four-layer **Clean Architecture** (C++17), decoupling business logic from hardware, making it unit-testable on host PCs.

## Table of Contents

- [Key Features](#key-features)
- [Added Functions & Modules](#added-functions--modules)
- [System Architecture (Clean Architecture)](#system-architecture-clean-architecture)
- [Hardware](#hardware)
- [Architecture](#architecture)
- [How the Firmware Boots](#how-the-firmware-boots)
- [Step 1 — Provisioning](#step-1--provisioning)
- [2-Stage Pairing Workflow (Quick Pairing + SoftAP)](#2-stage-pairing-workflow-quick-pairing--softap)
- [Local LAN HTTP Diagnostics (`/zeroconf/*`) & mDNS](#local-lan-http-diagnostics-zeroconf--mdns)
- [Step 2 — Dual Connectivity (WiFi + Cellular)](#step-2--dual-connectivity-wifi--cellular)
- [Step 3 — Measurement (Sensors → EKF → Volume)](#step-3--measurement-sensors--ekf--volume)
- [Step 4 — MQTT 5.0 Telemetry](#step-4--mqtt-50-telemetry)
- [Step 5 — Remote Configuration](#step-5--remote-configuration)
- [Step 6 — OTA Updates](#step-6--ota-updates)
- [MQTT Topics](#mqtt-topics)
- [Persistence (NVS)](#persistence-nvs)
- [LED Indicators](#led-indicators)
- [Installation & Build](#installation--build)
- [Project Structure](#project-structure)
- [Backend Implementation & Broker Compatibility](#backend-implementation--broker-compatibility)
- [License](#license)
- [Contact](#contact)
- [Support](#support)

---

## Key Features

### Measurement & Fusion
- **Joint 2D Extended Kalman Filter (EKF)**: Fuses level measurements with a joint state vector $x = [h, T]^T$ (liquid level in mm, temperature in °C). Pressure enters the filter via a genuine non-linear measurement model $h_P(x) = P_{sat}(T)$ with an analytical Jacobian $H_P = [0, \frac{dP_{sat}}{dT}(\hat{T})]$ derived directly from NIST Antoine equations. Includes a $3\sigma$ Mahalanobis gating threshold ($y^2 / S \le 9.0$) to reject outliers, leaks, and transducer faults. Covariances are updated in numerically stabilized Joseph form to maintain positive-definiteness on 32-bit floating point.
- **LPG Thermodynamics (GPA/NIST)**: Saturated liquid density is dynamically calculated via linear interpolation of Propane and Butane density tables based on a remote-configurable propane fraction (`propaneFraction` $\in [0.0, 1.0]$).
- **Billing Correction (VCF)**: Computes physical volume, total mass ($m = \rho(T) \cdot V$), and a standardized volume corrected to 15 °C (`liters_15c`) for billing accuracy.
- **Acoustic Model**: Speed of sound is estimated in the LPG *vapor* (not air) taking real-gas compressibility ($Z \approx 0.8$) and composition into account. Supports a physical reference reflector for automatic speed-of-sound calibration and drift correction.
- **Tilt Compensation**: Corrects ultrasonic level for tank pitch (axial sensor position offset de-bias) and integrates volume across the inclined cylinder segment via 24-point numerical quadrature with domain-safe trigonometric clamping.
- **Health Diagnostics**: Computes per-sensor health scores (0-100), detects pressure/temperature consistency anomalies against the Antoine vapor pressure curve, and flags physical device anomalies.
- **Autonomy Prediction**: Estimates consumption rate (L/day) using an Exponential Moving Average (EMA, $\alpha=0.2$) on volume reductions with noise rectification rejection and robust refill detection, and computes remaining operational days.

### Connectivity
- **Dual Uplink**: Smart dual connectivity with WiFi as the preferred link and automatic fallback to 4G/LTE cellular (SIM7600).
- **MQTT 5.0**: Native session handling, keep-alive, User Properties, and LWT (Last Will and Testament) offline announcements.
- **GPS Integration**: Provides latitude, longitude, and satellite validity for geolocation.

### Field Operation
- **Provisioning without Reflashing**: Interactive BLE GATT configuration, local captive portal over SoftAP, and ESP-Touch SmartConfig.
- **Secure OTA**: Firmware chunks pushed over MQTT with HMAC-SHA256 signature verification and partition verification.
- **NVS Configuration Map**: Stores calibration, connection, and geometry configurations using a 15-character namespace safety limit.

| Feature | Description |
|---|---|
| **Clean Architecture** | 4 decoupled layers (`Domain`, `Application`, `Infrastructure`, `Presentation`) with `Domain` + `Application` 100% compilable and testable on the host |
| **Pure LPG Physics & Thermodynamics** | Horizontal cylinder volume with hemispherical caps, saturated vapor pressure correlation, tilt compensation, acoustic time-of-flight speed-of-sound estimation, and strict non-finite (`NaN`/`Inf`) and non-positive dimension guards in `TankGeometry` and `SensorCalibrator` |
| **Quick Pairing (BLE + SmartConfig)** | Simultaneous **BLE GATT (`GLP-<DeviceID>`)** and **Wi-Fi SmartConfig (`ESP-Touch / AirKiss`)** triggered immediately upon holding the button for `5.0 s` |
| **SoftAP Portal (`GLP-CONFIG-<DeviceID>`)** | Stage 2 provisioning portal triggered by a 2nd `5.0 s` long press, disabling background STA `autoReconnect` (`WiFi.setAutoReconnect(false)`) for channel stability and supporting short-press cancellation plus `GET /device` + `POST /ap` JSON endpoints |
| **Complete GATT Callbacks & Unified JSON Frame** | Full read/write support across GATT characteristics (`port`, `tank_radius_cm`, `tank_length_cm`, `device_key`, write-only secrets `apn_pass` / `mqtt_pass` / `ota_hmac_key` / `wifi_pass` / `bind_token`), DIS `0x180A` (`VESIS-GLP-S3`, `v1.0.2`), and bounded (`<= 2048` B) JSON / `Key=Value` frames (`0x0014`) |
| **Local LAN HTTP Server (`:8081`) + mDNS** | Local endpoints `/zeroconf/info` (`GET`/`POST`), `/zeroconf/signal_strength`, `/zeroconf/sled`, `/zeroconf/wifi`, `/zeroconf/config`, `/zeroconf/unlink`, and `/zeroconf/ota_unlock` advertised via `_iot._tcp.local` mDNS + secret-free UDP `:48899` (`IOT_DISCOVER`) enforcing `AES-128-CBC` (`MD5(deviceKey)`) encrypted envelopes whenever `account_bound` is active |
| **Non-Blocking LED Indicator (`100 ms`)** | Multi-pattern state machine (`QuickPairing`, `CompatibleAp`, `Connecting`, `Operational` with `sledOnline`, `Anomaly`, `Error`) |
| **Stationary Tank Drift Filter & Tamper Guard (`GTRDF` / `GTTOW` / `GTGEO`)** | Pins stationary LPG tank GPS coordinates within `30 m` (`GTRDF`) and flags unauthorized tank relocation (`tamper_moved`, `>= 50 m` displacement) |
| **Seismic / Mechanical Shock & Cellular Jamming Guard (`GTCRA` / `GTJDC`)** | Detects mechanical impacts or seismic shocks (`|g - 1.0| >= 1.2g`) on the MPU6050 (`Mpu6050TiltProvider`), auto-resolves SIM7600 carrier APN from MCC/MNC (`apn.bin` table) with empty default `apn = ""`, and reports cellular RF jamming (`cellular_jamming`) in `security_guard` |
| **Cellular LBS & Cell ID Positioning (`AT+CPSI?` / `AT+CEREG=2` / `AT+CLBS=1,1`)** | Enriches `domain::GpsFix` (`TinyGpsProvider`) with serving cell tower parameters (`mcc`, `mnc`, `lac`, `cell_id`, `cell_key`) from the SIM7600 modem (`getSimLbsSnapshot`) and falls back to base-station coordinates (`AT+CLBS=1,1`, `positioning_source = "LBS"` / `"LBS_CELL_ID"`, `lbs_fallback = true`) when the NEO-6M GPS has no satellite fix, without triggering false `tamper_moved` tank relocation alarms |
| **Family Identity & Dynamic `credential_mode`** | Advertises 7-byte VESIS BLE Manufacturer Data (`0xFFFF` `'V','S'`, `device_code = 0x04`) and exposes `device_family = "glp_pressure"` with dynamic `credential_mode` (`"apn"` vs `"adopt_only"` when pre-pairing SIM7600 probe resolves carrier APN or Wi-Fi is active while unbound) for 1-tap account adoption |
| **Account Binding & Cryptographic Unlink (`account_bound`)** | Persists `acct_bound` in NVS to preserve credentials across Wi-Fi/4G outages, while verified unlinking (`devices/{device_id}/unlink/command` + `unlink/ack`, MQTT 5.0 `0x87` `ACCOUNT_UNLINKED:<proof>`, or `POST /zeroconf/unlink` validated via constant-time `SHA256(deviceKey + ":UNLINK:" + deviceId)[0..31]`) resets into Quick Pairing |
| **Firmware Stability & Resilience Hardening** | `RTC_NOINIT_ATTR` boot/reboot diagnostics (`boot_count`, `unexpected_reboots`, `wdt_offences`, `reset_reason`) + 2-stage `esp_timer` loop watchdog (`EspSystemControl`), non-blocking `FirmwareController` exponential reconnect backoff (`2 s` → `60 s` + jitter) keeping the 2D EKF and GPS sampling live while offline, dynamic `ESP32_MQTTv5::begin(getActiveNetworkClient(), ...)` socket re-binding across Wi-Fi ↔ `SIM7600` failover, `12`-slot bounded store-and-forward queue (`<= 2560` B, drained `<= 2` frames/tick) for critical anomaly/tamper/seismic/jamming snapshots, `SIM7600` unresponsive-modem auto-recovery (`300 s` cooldown, suppressed during OTA), and `+15 m` `tamper_moved` exit hysteresis (`>= 50 m` set / `< 35 m` clear) |
| **Native MQTT 5.0 + Secure OTA** | Powered by `ESP32_MQTTv5` (`v1.0.10`) and `MQTTOTAv5` (`v1.0.6`) with `WiFiClientSecure` (`ISRG Root X1` CA verification on `:8883`/`:8084` vs plain TCP only on `:1883`), strict packet/property bounds validation, periodic telemetry, status envelopes, remote configuration updates, and `HMAC-SHA256` verified multi-chunk OTA updates |

---

## Added Functions & Modules

### 1. Domain Layer (`src/Domain/`)
- `DeviceConfig` ([`DeviceConfig.h`](src/Domain/Entities/DeviceConfig.h)): Added `deviceKey`, `bindToken`, and `sledOnline` attributes.
- `IndicatorStatus`, `IIndicator::update()`, `IIndicator::setSledOnline()`, `IIndicator::isSledOnline()` ([`IIndicator.h`](src/Domain/Interfaces/IIndicator.h)): Added states `Provisioning`, `QuickPairing`, `CompatibleAp`, `Connecting`, `Operational`, `OtaProgress`, `Anomaly`, and `Error`.
- `ButtonEvent`, `IButtonHandler` ([`IButtonHandler.h`](src/Domain/Interfaces/IButtonHandler.h)): Pure interface for physical button handling (`None`, `ShortPress`, `LongPress`).
- `IConfigRepository::saveSledOnline()` ([`IConfigRepository.h`](src/Domain/Interfaces/IConfigRepository.h)).

### 2. Application Layer (`src/Application/`)
- `CryptoUtils` ([`CryptoUtils.h`](src/Application/Services/CryptoUtils.h), [`CryptoUtils.cpp`](src/Application/Services/CryptoUtils.cpp)):
  - `computeMd5()`
  - `deriveLanKey()`
  - `aes128CbcEncryptPkcs7()`
  - `aes128CbcDecryptPkcs7()`
  - `base64Encode()`
  - `base64Decode()`
  - `decryptZeroconfPayload()`
  - `encryptZeroconfPayload()`

### 3. Infrastructure & Presentation Layers (`src/Infrastructure/`, `src/Presentation/`)
- `GpioButton` ([`GpioButton.h`](src/Infrastructure/Button/GpioButton.h), [`GpioButton.cpp`](src/Infrastructure/Button/GpioButton.cpp)):
  - `onButtonFallingEdgeIsr()`, `init()`, `update()`, `isPhysicallyPressed()` (`25 ms` sample tick, `50 ms` debounce filter, and immediate `LongPress` emission at `5,000 ms`).
- `GpioIndicator` ([`GpioIndicator.h`](src/Infrastructure/Indicator/GpioIndicator.h)):
  - `setSledOnline()`, `isSledOnline()`, `show()`, `update()`.
- NVS Persistence ([`nvs_config.h`](src/Infrastructure/Config/nvs_config.h), [`nvs_config.cpp`](src/Infrastructure/Config/nvs_config.cpp), [`NvsConfigRepository.h`](src/Infrastructure/Config/NvsConfigRepository.h)):
  - `getDefaultChipId()`, `getDefaultDeviceKey()`, `saveSledOnlineNvs()`, `isAccountBound()`, `setCellularProvisioningSnapshot()`, `resolveDeviceCredentialMode()`, `computeUnlinkProofHex()`, and `verifyUnlinkProof()`.
- Quick Pairing & SoftAP Provisioning ([`ble_provisioning.h`](src/Infrastructure/Provisioning/ble_provisioning.h), [`ble_provisioning.cpp`](src/Infrastructure/Provisioning/ble_provisioning.cpp), [`wifi_ap_provisioning.h`](src/Infrastructure/Provisioning/wifi_ap_provisioning.h), [`wifi_ap_provisioning.cpp`](src/Infrastructure/Provisioning/wifi_ap_provisioning.cpp), [`ProvisioningPortals.h`](src/Infrastructure/Provisioning/ProvisioningPortals.h)):
  - `parseJsonCredentials()`, `parseKeyValueFrame()`, `parseFrame()`
  - `PortWriteCallback`, `FloatWriteCallback`, `DevKeyCallback`, `BindTokenCallback`, `FrameCallback`, `SaveCallback`
  - `runQuickPairing()`
  - `BleProvisioningPortal::runInteractive()`
  - `WifiApProvisioningPortal::runInteractive()`
  - `runPairingWorkflow()` in [`main.cpp`](src/Presentation/main.cpp).
- Local LAN Zeroconf Server ([`LanZeroconfServer.h`](src/Infrastructure/Net/LanZeroconfServer.h), [`LanZeroconfServer.cpp`](src/Infrastructure/Net/LanZeroconfServer.cpp)):
  - `loop()`, `notifyMdnsStateChange()`, `startServer()`, `stopServer()`, `registerEndpoint()`, `dispatchZeroconf()`.
- Stationary Tank Security & Cellular Intelligence ([`TinyGpsProvider.h`](src/Infrastructure/Gps/TinyGpsProvider.h), [`Mpu6050TiltProvider.h`](src/Infrastructure/Sensors/Mpu6050TiltProvider.h), [`sim_module.cpp`](src/Infrastructure/Net/sim_module.cpp)):
  - `TinyGpsProvider::location()` with Haversine static drift pinning (`GTRDF`, `<= 30 m`), unauthorized tank relocation tamper alarm with `+15 m` exit hysteresis (`GTTOW` / `GTGEO`, `>= 50 m` set / `< 35 m` clear), and SIM7600 LBS Cell ID / `AT+CLBS=1,1` fallback enrichment (`getSimLbsSnapshot`).
  - `Mpu6050TiltProvider::read()` with 3-axis acceleration magnitude (`accelMagnitudeG`) and seismic/mechanical shock detection (`GTCRA`, `seismicImpactDetected`).
  - `autoResolveApnFromImsi()`, `getSimLbsSnapshot()` (`AT+CPSI?`, `+CEREG=2`/`+CGREG=2`/`+CREG=2`, `AT+CLBS=1,1`), `recoverSimModemIfAllowed()` (`300 s` cooldown, suppressed during OTA), `getSimModemRecoveries()`, `isSimJammingDetected()`, and `getSimResolvedApn()` in `sim_module.cpp`.
- Boot Diagnostics, Watchdog & Offline Store-and-Forward ([`EspSystemControl.h`](src/Infrastructure/System/EspSystemControl.h), [`Mqttv5Transport.cpp`](src/Infrastructure/Messaging/Mqttv5Transport.cpp), [`mqtt_client.cpp`](src/Infrastructure/Messaging/mqtt_client.cpp), [`FirmwareController.cpp`](src/Application/Controllers/FirmwareController.cpp)):
  - `EspSystemControl::initBootAndWatchdog()`, `heartbeat()`, `setWatchdogPaused()`, and `markGracefulReboot()` backed by `RTC_NOINIT_ATTR` and a periodic `esp_timer` 2-stage watchdog.
  - `Mqttv5Transport` `12`-slot bounded store-and-forward queue (`<= 2560` B, `flushQueue(2)` paced drain) buffering critical anomaly/tamper/seismic/jamming snapshots while `TelemetryService::loop()` keeps 2D EKF fusion running offline.
  - Single-owner exponential reconnect backoff (`2 s` → `60 s` + jitter) in `FirmwareController::runConnecting()` with `mqtt.setAutoReconnect(false)` and `mqtt.begin(getActiveNetworkClient(), ...)` active-socket re-binding on every reconnect.

---

## System Architecture (Clean Architecture)

```mermaid
flowchart TD
    subgraph Presentation["Presentation (Composition Root)"]
        MAIN["src/Presentation/main.cpp"]
    end

    subgraph Application["Application (Use Cases)"]
        FCTRL["FirmwareController"]
        CFGS["ConfigService"]
        CONNS["ConnectivityService"]
        TELS["TelemetryService"]
        CRYP["CryptoUtils"]
    end

    subgraph Domain["Domain (Entities + Interfaces + LPG Physics)"]
        MATH["TankGeometry / LpgThermo / AcousticModel / SensorFusion / StateEkf"]
        ENT["DeviceConfig / SensorSample / SensorCalibration / VolumeEstimate"]
        INT["IConfigRepository / IIndicator / IButtonHandler / ITelemetryTransport"]
    end

    subgraph Infrastructure["Infrastructure (ESP32-S3 Adapters)"]
        SENS["Esp32RawSensorReader / Mpu6050TiltProvider / TinyGpsProvider"]
        NET["CellularLink / WifiLink / Mqttv5Transport / LanZeroconfServer"]
        PROV["ble_provisioning (Quick Pairing) / wifi_ap_provisioning"]
        UI["GpioButton / GpioIndicator / NvsConfigRepository"]
    end

    MAIN --> FCTRL
    MAIN --> Infrastructure
    FCTRL --> CFGS
    FCTRL --> CONNS
    FCTRL --> TELS
    Application --> Domain
    Infrastructure -- "Implements" --> Domain
```

---

## Hardware

**Board:** ESP32-S3-WROOM-1-**N16R8** — 16 MB flash, 8 MB octal PSRAM, 3.3 V logic.

Physical pins are mapped in a centralized location:
[BoardConfig.h](src/Infrastructure/Config/BoardConfig.h).

| Component | Model | Interface | Pins (S3) | Details / Configuration |
|---|---|---|---|---|
| **MCU Board** | ESP32-S3 DevKitC-1 | - | - | 16 MB Flash, 8 MB Octal PSRAM |
| **4G/LTE module** | SIM7600 | UART1 | RX=17, TX=18, PWR=4 | Cell link |
| **GPS** | generic NMEA | UART2 | RX=16, TX=15 | Geolocation |
| **Ultrasonic** | HC-SR04 / JSN-SR04T | Digital | TRIG=5, ECHO=6 | Level sensor time of flight |
| **External ADC** | ADS1115 (16-bit) | I2C (0x48) | SDA=S3 Def, SCL=S3 Def | High precision analog converter |
| **Pressure Sensor** | Analog 0.5V-4.5V | ADC (ADS1115) | Channel A0 | Digitalized over external ADC |
| **Temperature Sensor**| Pt1000 RTD | ADC (ADS1115) | Channel A1 | Divisor with reference resistor |
| **Status LED** | Onboard WS2812 / GPIO | Digital | GPIO 48 | RGB / Status signaling |
| **Boot Button** | BOOT button | Digital | GPIO 0 (pull-up) | Forced provisioning trigger |

> [!WARNING]
> The ESP32-S3 operates on 3.3 V. 5 V signals from sensors (e.g., JSN-SR04T ECHO or 5 V analog pressure sensor outputs) MUST pass through a voltage divider or level shifter before reaching the ESP32-S3 pins or the ADC inputs.

---

## Architecture

Built on a four-layer **Clean Architecture**, enforcing the dependency rule where dependencies point strictly inward:

```text
Presentation ──► Application ──► Domain ◄── Infrastructure
        └───────────────► Infrastructure ──────────┘
```

| Layer | Responsibility | Directory | Dependencies |
|---|---|---|---|
| **Domain** | Entities, interfaces, EKF, sensor fusion, thermodynamics, and acoustic models. Pure C++17, no framework code. | [Domain](src/Domain) | None |
| **Application** | Services (Config, Connectivity, Telemetry), DTOs, and the system state controller. Decoupled orchestration. | [Application](src/Application) | Domain |
| **Infrastructure** | Concrete implementations (WiFi, Cellular, MQTT, NVS, ADS1115 ADC, GPS, Ble/SoftAP provisioning, OTA). | [Infrastructure](src/Infrastructure) | Domain |
| **Presentation** | Setup and main loop execution. Serves as the composition root using manual dependency injection. | [Presentation](src/Presentation) | Domain, Application, Infrastructure |

> Namespaces: `glp::domain`, `glp::app`, `glp::infra`, `glp::board`.

---

## How the Firmware Boots

`Presentation/main.cpp` instantiates all infrastructure elements, injects them into application services, and passes control to `FirmwareController`:

```cpp
void setup() {
    // 1. Initialize peripherals (NVS, raw sensors, GPS)
    // 2. Load persistent configurations from NVS
    // 3. Build dependency graph (DI) and instantiate application services
    // 4. Decide initial state:
    controller.setup(shouldForceProvisioning()); // Holding BOOT pin >5s forces provisioning
}

void loop() {
    controller.tick(); // Runs one iteration of the active state machine
}
```

The state machine lifecycle:

```text
[First boot / BOOT >5s held]
        │
        ▼
   PROVISIONING ──(config saved)──► reboot
        │  LED: Fast blink
        ▼
   CONNECTING ──(link + MQTT OK)──► OPERATIONAL
        │  LED: Slow blink            │  LED: Solid
        └──────────────◄─(link lost)──┘
```

---

## Step 1 — Provisioning

On first boot (unprovisioned flag in NVS) or if the **BOOT button** is held for **> 5 seconds** at startup, the device enters the `PROVISIONING` state. It runs three provisioning portals **sequentially** with timeouts until valid configuration data is saved:

```text
PROVISIONING
 ├─ 1) BLE Portal (30s)        NimBLE Service. Advertises as "GLP-<device_id>"
 ├─ 2) SoftAP Portal (5 min)   Access Point "GLP-CONFIG-<device_id>", Gateway 192.168.4.1
 └─ 3) SmartConfig (2 min)     Native ESP-Touch v1 (WiFi credentials only)
        │
        └─ config received → NVS write → auto-reboot
```

### BLE GATT Specification
The BLE provisioning portal starts a GATT Server with Service UUID `12345678-1234-1234-1234-123456789abc`, Standard Bluetooth Device Information Service `0x180A` (`"VESIS-GLP-S3"`, `"v1.0.2"`, `"ESP32-S3"`, `"VESIS"`), and 7-byte Manufacturer Specific Data `[0xFF, 0xFF, 'V', 'S', stateByte, 0x04, provFlags]` (`device_code = 0x04`, `device_family = "glp_pressure"`). 
Clients can configure the device via the following characteristic UUIDs (secret fields are strictly write-only):

| Characteristic UUID | Parameter | Permissions / Type & Description |
|---|---|---|
| `aaaaaaaa-bbbb-cccc-dddd-000000000001` | `apn` | `READ` / `WRITE` — Cellular APN string (default `""` for SIM7600 auto-APN) |
| `aaaaaaaa-bbbb-cccc-dddd-000000000002` | `apn_user` | `READ` / `WRITE` — Cellular APN username |
| `aaaaaaaa-bbbb-cccc-dddd-000000000003` | `apn_pass` | `WRITE` — Write-only cellular APN password |
| `aaaaaaaa-bbbb-cccc-dddd-000000000004` | `mqtt_broker` | `READ` / `WRITE` — MQTT broker host string |
| `aaaaaaaa-bbbb-cccc-dddd-000000000005` | `mqtt_port` | `READ` / `WRITE` — MQTT port (sent as string) |
| `aaaaaaaa-bbbb-cccc-dddd-000000000006` | `mqtt_user` | `READ` / `WRITE` — MQTT username |
| `aaaaaaaa-bbbb-cccc-dddd-000000000007` | `mqtt_pass` | `WRITE` — Write-only MQTT password |
| `aaaaaaaa-bbbb-cccc-dddd-000000000008` | `device_id` | `READ` / `WRITE` — Unique device identifier (defaults to 12-char eFuse `<ChipID>`) |
| `aaaaaaaa-bbbb-cccc-dddd-000000000009` | `tank_radius_cm`| `READ` / `WRITE` — Tank inner radius (cm) |
| `aaaaaaaa-bbbb-cccc-dddd-000000000010` | `tank_length_cm`| `READ` / `WRITE` — Tank inner length (cm) |
| `aaaaaaaa-bbbb-cccc-dddd-000000000011` | `ota_hmac_key` | `WRITE` — Write-only HMAC security key |
| `aaaaaaaa-bbbb-cccc-dddd-000000000012` | `wifi_ssid` | `READ` / `WRITE` — WiFi SSID string |
| `aaaaaaaa-bbbb-cccc-dddd-000000000013` | `wifi_pass` | `WRITE` — Write-only WiFi password string |
| `aaaaaaaa-bbbb-cccc-dddd-000000000014` | `frame_json` | `READ` / `WRITE` / `NOTIFY` — Unified JSON (`<= 2048` B chunk reassembly) or `Key=Value` frame (`READ` identity + `credential_mode` / `WRITE` config / `NOTIFY` ACK) |
| `aaaaaaaa-bbbb-cccc-dddd-000000000015` | `device_key` | `READ` — Factory cryptographic device key (`apikey`) |
| `aaaaaaaa-bbbb-cccc-dddd-000000000016` | `bind_token` | `WRITE` — Write-only user account claim token (`bind_token`) |
| `aaaaaaaa-bbbb-cccc-dddd-000000000099` | `save` | `WRITE` / `READ` / `NOTIFY` — Write `"SAVE"` or any value to persist config & reboot |

---

## 2-Stage Pairing Workflow (Quick Pairing + SoftAP)

1. **Stage 1 — Quick Pairing (`GLP-<DeviceID>` + SmartConfig)**:
   - Triggered on unprovisioned first boot or immediately upon holding the physical button for **5.0 seconds** (without waiting for release). Before advertising, the firmware probes the SIM7600 modem (`setCellularProvisioningSnapshot`) so `0x0014` and BLE advertisement flags expose `credential_mode: "adopt_only"` (`adopt_ready: true`) when carrier APN or Wi-Fi is already active while `!account_bound`, or `"apn"` otherwise.
   - The status LED emits **2 short flashes + pause** (`100/100/100/700 ms`).
   - The ESP32-S3 advertises the BLE GATT service `GLP-<DeviceID>` (accepting individual characteristics, unified JSON frames on `0x0014`, and `adopt_only` account-binding bundles without overwriting stored Wi-Fi/APN) and listens for **Wi-Fi SmartConfig (`ESP-Touch / AirKiss`)** simultaneously.
2. **Stage 2 — Compatible SoftAP Portal (`GLP-CONFIG-<DeviceID>`)**:
   - Holding the button for another **5.0 seconds** while in Quick Pairing cleanly tears down NimBLE and switches to the SoftAP `GLP-CONFIG-<DeviceID>` (password `glp12345`, IP `192.168.4.1`, `WiFi.setAutoReconnect(false)`) with fast continuous blinking (`100 ms ON / 100 ms OFF`).
   - Exposes both the pre-populated HTML form and the Compatible Pairing JSON endpoints (`GET /device`, `POST /ap` with `device_family = "glp_pressure"`, `device_code = 4`, `credential_mode`, `apn_auto_detected`, `adopt_ready`, and `account_bound`).
   - A **short press** cancels pairing mode and resumes normal operation; **5 rapid short presses** (`<= 650 ms` gap, `<= 3200 ms` window) or a **10.0-second continuous hold** (`5.0 s` + `5.0 s` extra, waiting for `GPIO 0` release before reboot) performs a physical factory reset back to Stage 1 Quick Pairing.

---

## Local LAN HTTP Diagnostics (`/zeroconf/*`) & mDNS

When the Wi-Fi link is active, [`LanZeroconfServer`](src/Infrastructure/Net/LanZeroconfServer.h) listens on HTTP port **`8081`**, advertises `_iot._tcp.local` (`iot_<DeviceID>.local`, TXT `type=glp_pressure`) via mDNS, and answers local UDP broadcast discovery probes on port **`48899`** (`IOT_DISCOVER`):

| HTTP `:8081` Endpoint | Description |
|---|---|
| `/zeroconf/info` (`GET` / `POST`) | Returns `deviceid`, `device_family`, `credential_mode`, `account_bound`, `sledOnline`, cellular `apn`, tank geometry (`tankRadiusCm`, `tankLengthCm`, `tankHeightCm`, `propaneFraction`), and Wi-Fi `rssi` |
| `/zeroconf/signal_strength` | Returns Wi-Fi signal strength (`signalStrength` in dBm) |
| `/zeroconf/sled` | Enables or disables the online status LED (`{"sledOnline":"on"\|"off"}`) |
| `/zeroconf/wifi` | Updates Wi-Fi credentials, cellular `apn` (`apn`, `apn_user`, `apn_pass`), and MQTT 5.0 broker in NVS |
| `/zeroconf/config` | Updates cellular `apn`, MQTT 5.0 broker, and LPG tank geometry (`tank_radius_cm`, `tank_length_cm`, `tank_height_cm`, `propane_fraction`) in NVS |
| `/zeroconf/unlink` | Cryptographically verified local account unlink (`unlink_proof = SHA256(deviceKey + ":UNLINK:" + deviceId)[0..31]`); wipes credentials, sets `account_bound = false`, and reboots into Stage 1 Quick Pairing |
| `/zeroconf/ota_unlock` | Unlocks local OTA updates |

---

## Step 2 — Dual Connectivity (WiFi + Cellular)

`ConnectivityService` manages network link lifecycle and socket routing:

- **Priority Uplink (WiFi)**: If `wifi_ssid` is configured, it attempts WiFi connection (`WifiLink`).
- **Backup Uplink (4G SIM7600)**: If WiFi fails or is not configured, it initializes `CellularLink` via TinyGSM.
- **Bridge Socket**: `NetworkClient::getActiveNetworkClient()` binds the MQTT socket to either the native `WiFiClient` or `TinyGsmClientBridge`.
- **Time Synchronization**: On connection, registers with NTPServer to fetch UTC time for telemetric timestamping.

---

## Step 3 — Measurement (Sensors → EKF → Volume)

The measurement pipeline runs every **30 seconds**:

```text
Raw Inputs                     Signal Processing                     Outputs & States
─────────────────              ─────────────────                     ─────────────────
Ultrasonic tFlight ──► [Acoustic Model] ──► Level d ─────────────────┐
Pt1000 Temp V ───────► [Calibration]   ──► Temp Pt1000 ──────────────┼──► [State EKF (2D)]
Pressure V ──────────► [Calibration]   ──► Pressure P_meas (bar) ────┘    ├─ Level h_est ──► [Tilt & Volume] ──► volume, gallons, %
                                                                          └─ Temp t_est  ──► [LpgThermo] ──────► density, mass, liters_15c

* Note: Pressure also passes through a separate 1D Kalman filter solely for telemetry reporting smoothing.
```

### 1. Extended Kalman Filter (EKF) Formulation
Fuses ultrasonic liquid distance, Pt1000 RTD resistance, and vapor pressure using a joint 2D state vector $x = [h, T]^T$ (liquid level in mm, temperature in °C).

#### Process Model (Random Walk):
$$x_k = x_{k-1} + w_k, \quad w_k \sim \mathcal{N}(0, Q)$$
$$P_{k|k-1} = P_{k-1|k-1} + Q$$
Where process covariance $Q = \text{diag}(q_h, q_T)$ with $q_h = 0.005\text{ mm}^2$ and $q_T = 0.01\text{ }^\circ\text{C}^2$.

#### Measurement Models & Analytical Jacobian:
1. **Ultrasonic Level (Linear)**:
   $$z_h = h + v_h, \quad H_h = \begin{bmatrix} 1 & 0 \end{bmatrix}, \quad r_h = 2.5\text{ mm}^2$$
2. **Pt1000 Temperature (Linear)**:
   $$z_T = T + v_T, \quad H_T = \begin{bmatrix} 0 & 1 \end{bmatrix}, \quad r_T = 0.25\text{ }^\circ\text{C}^2$$
3. **Saturated Vapor Pressure (Non-Linear)**:
   $$z_P = P_{sat}(T) + v_P, \quad r_P = 0.5\text{ bar}^2$$
   The expected vapor pressure is evaluated via the Antoine equation at the prior estimated temperature $\hat{T}$:
   $$\log_{10}(P) = A - \frac{B}{C + T_K} \implies P_{sat}(T_K) = 10^{A - \frac{B}{C + T_K}}$$
   The non-linear Jacobian row $H_P$ is computed **analytically in $O(1)$** without iterative bisection:
   $$H_P = \begin{bmatrix} \frac{\partial P_{sat}}{\partial h} & \frac{\partial P_{sat}}{\partial T} \end{bmatrix} = \begin{bmatrix} 0 & J_T \end{bmatrix}$$
   Where:
   $$J_T = \frac{dP_{sat}}{dT} = \ln(10) \cdot P_{sat}(T_K) \cdot \frac{B}{(C + T_K)^2}$$
   Weighted across propane and butane fractions:
   $$J_{T,mix} = f_{propane} \cdot J_{T,propane} + (1 - f_{propane}) \cdot J_{T,butane}$$

#### Gating & Numerical Stabilization:
- **Mahalanobis Innovation Gate ($3\sigma$)**: Outlier measurements (leaks, disconnected transducers, abrupt depressurization) are rejected before corrupting the state:
  $$d^2 = \frac{y_P^2}{S_P} \le 9.0 \quad \left(y_P = z_P - P_{sat}(\hat{T}), \quad S_P = J_T^2 p_{11} + r_P\right)$$
- **Joseph-Form Covariance Update**: Guarantees positive-definiteness on 32-bit single-precision floating point:
  $$P_k = (I - K_k H_k) P_{k|k-1} (I - K_k H_k)^T + K_k R_k K_k^T$$
- **Variance Floor**: $p_{00} \ge 10^{-6}\text{ mm}^2, p_{11} \ge 10^{-6}\text{ }^\circ\text{C}^2$ to prevent zero/negative variance collapse.

### 2. Acoustic Model (Sound Speed in Vapor)
The speed of sound $c$ in LPG vapor varies heavily with temperature and gas mixture:
- **Primary Source (Reflector)**: If a physical reference reflector is mounted at distance $D_{ref}$:
  $$c = \frac{2 \cdot D_{ref}}{t_{ref}} \text{ (m/s)}$$
- **Fallback Source (Thermodynamics)**: Based on real-gas speed of sound model:
  $$c = \sqrt{\frac{\gamma \cdot Z \cdot R \cdot T_K}{M}}$$
  Where compressibility $Z \approx 0.8$, universal gas constant $R = 8.314\text{ J/(mol}\cdot\text{K)}$, and heat capacity ratio $\gamma$ and molar mass $M$ are calculated by composition weighting via `propaneFraction`.
- **Distance to Liquid**: $d = \frac{c \cdot t_{flight}}{2 \cdot 1000}\text{ (mm)}$ (gated to $t_{flight} > 0$).
- **Calculated Level**: $h = H - d - mountOffset$, clamped to $[0, 2R]$. If tank height $H$ is unconfigured ($\le 0$), it automatically defaults to nominal diameter $2R$.

### 3. Tilt Correction (Tilted Tank Volume)
- **Axial Sensor Offset**: If the sensor is mounted off-center by $x_{sensor}$:
  $$h_{center} = h_{measured} - x_{sensor} \cdot \tan(\theta_{pitch})$$
- **Volume Integration**: Volume is numerical-integrated along the pitch angle using a 24-node midpoint quadrature:
  $$V_{Liters} = \sum_{i=1}^{24} \frac{A(h(x)) \cdot dx}{10^6}$$
  Where local height $h(x) = \text{clamp}(h_{center} + x \cdot \tan(\theta_{pitch}), 0, 2R)$, and $dx = L / 24$.
- **Trigonometric Domain Safeguard**:
  $$\theta = 2 \cdot \arccos\left(\text{clamp}\left(\frac{R - h}{R}, -1.0, 1.0\right)\right)$$
  Preventing floating-point domain errors ($\text{NaN}$) at empty ($h=0$) or full ($h=2R$) tank states.

### 4. Thermodynamics, Mass, and Autonomy
- **Density ($\rho$)**: Linearly interpolated from saturated liquid density tables for Propane and Butane at estimated EKF temperature.
- **Custody Transfer ($V_{15}$)**: Computes standardized volume corrected to 15 °C for billing:
  $$V_{15} = \frac{m}{\rho(15)}$$
  Where mass $m = \rho(T) \cdot V_{measured}$.
- **Diagnostics**:
  - **Health Scores (0-100)**:
    - Ultrasonic: 0 if invalid; 60 if gas-speed model and reflector disagree.
    - Temperature: 0 if invalid; 50 if outside physical range $[-40, 60]^\circ\text{C}$.
    - Pressure: $100 - |P_{measured} - P_{Antoine}(T)| \cdot 15$, clamped to $[0, 100]$.
  - **Consumption & Autonomy**: Average consumption rate (L/day) with noise rectification filter and automatic refill detection ($>5$ L increases reset baseline without counting as consumption):
    $$\text{Remaining Days} = \frac{V_{measured}}{\text{ConsumptionRate (L/day)}}$$

---

## Step 4 — MQTT 5.0 Telemetry

Every 30 seconds, the device publishes telemetric data to `glp/telemetria/{device_id}`. Telemetry is suppressed during OTA updates.

```json
{
  "Device": {
    "ChipId": "A1B2C3D4E5F6",
    "ChipType": "ESP32-S3",
    "MacAddress": "XX:XX:XX:XX:XX:XX",
    "FirmwareVersion": "v1.0.2",
    "DeviceId": "A1B2C3D4E5F6",
    "IMEI": "",
    "IMSI": "",
    "status": "connected",
    "TypeConexion": "Wifi",
    "IPAddress": "192.168.1.100"
  },
  "Timestamp": "2026-07-03T10:30:00.123Z",
  "Details": {
    "sensors_raw": {
      "level_mm": 326.3,
      "pressure_bar": 6.24,
      "temp_celsius": 28.1
    },
    "sensors_filtered": {
      "level_mm": 325.8,
      "pressure_bar": 6.21,
      "temp_celsius": 27.9,
      "kalman_uncertainty_mm": 0.07
    },
    "volume": {
      "liters": 145.3,
      "gallons": 38.4,
      "percentage": 72.1,
      "density_kg_l": 0.563,
      "mass_kg": 81.8,
      "liters_15c": 143.9,
      "anomaly": false
    },
    "tank": {
      "radius_cm": 45.0,
      "length_cm": 120.0
    },
    "gps": {
      "lat": 18.4861,
      "lng": -69.9312,
      "valid": true,
      "positioning_source": "GPS",
      "lbs_fallback": false,
      "lbs": {
        "mcc": "370",
        "mnc": "02",
        "lac": "01A4",
        "cell_id": "003B9AC9",
        "accuracy_m": 0.0,
        "cell_key": "370-02-01A4-003B9AC9"
      }
    },
    "rssi": -78,
    "free_heap": 210000,
    "uptime": 3600000,
    "health": {
      "ultrasonic": 100.0,
      "pressure": 95.5,
      "temperature": 100.0
    },
    "vapor_check": {
      "p_measured": 6.21,
      "p_antoine": 6.35,
      "residual": -0.14
    },
    "consumption": {
      "l_per_day": 12.4,
      "remaining_days": 11.7
    },
    "acoustic": {
      "c_used_ms": 226.5,
      "source": "gas_model",
      "healthy": true
    }
  }
}
```

---

## Step 5 — Remote Configuration

With the device online, it listens to the configuration topic `glp/config/{device_id}`. Incoming JSON payloads are parsed dynamically and values are applied immediately to NVS. When geometry parameters change, the EKF filter is reset to converge with the new parameters.

Supported remote configuration fields:

```json
{
  "tank_radius_cm": 45.0,
  "tank_length_cm": 120.0,
  "mqtt_broker": "broker.hivemq.com",
  "mqtt_port": 1883,
  "ota_hmac_key": "s3cr3t-k3y",
  "tank_height_cm": 95.0,
  "mount_offset_cm": 5.0,
  "press_slope": 10.0,
  "press_offset": -0.5,
  "temp_r_ref": 1000.0,
  "temp_v_exc": 3.30,
  "temp_offset_c": 0.0,
  "propane_fraction": 0.7,
  "sensor_axial_cm": 10.0,
  "ref_distance_cm": 0.0
}
```

---

## Step 6 — OTA Updates

Firmware updates are sent asynchronously via MQTT using the `MQTTOTAv5` library:
- **Transport**: Base64 encoded chunks.
- **Verification**: SHA-256 and HMAC-SHA256 signature verification.
- **Failsafe**: If execution fails after an update, the ESP-IDF OTA bootloader performs an automatic rollback to the previous partition.
- **State Blocking**: Telemetry publishing is suppressed during active updates.

---

## MQTT Topics

| Topic | Direction | Content |
|---|---|---|
| `glp/telemetria/{device_id}` | Device → Broker | Telemetry payload JSON |
| `glp/status/{device_id}` | Device → Broker | Will Message (`WillDelay = 5` s): `{"status":"offline","device_id":"..."}` |
| `glp/config/{device_id}` | Broker → Device | Live configuration adjustments JSON |
| `devices/{device_id}/unlink/command` | Broker → Device | Cryptographically verified account unlink (`unlink_proof = SHA256(deviceKey + ":UNLINK:" + deviceId)[0..31]`); also enforced on MQTT 5.0 `CONNACK`/`DISCONNECT` `0x87` (`ACCOUNT_UNLINKED:<proof>`) |
| `devices/{device_id}/unlink/ack` | Device → Broker | Confirmation JSON (`{"device_id":"...","status":"UNLINKED"}`) published prior to credential wipe |
| `ota/{device_id}` | Broker → Device | Firmware in Base64 chunks |
| `ota/{device_id}/progress` | Device → Broker | OTA progress update percent |
| `ota/{device_id}/success` | Device → Broker | OTA successful installation report |
| `ota/{device_id}/error` | Device → Broker | OTA failure reason payload |

---

## Persistence (NVS)

The persistent storage parameters are managed by the `Preferences` API under the `glp-config` namespace. Due to the 15-character key limit enforced by NVS in ESP-IDF/Arduino, names are mapped as follows:

| NVS Key | JSON Payload Key | C++ Domain Struct Field | Type | Default Value |
|---|---|---|---|---|
| `apn` | `apn` | `apn` | String | `""` (auto-resolved via SIM7600 MCC/MNC) |
| `apn_user` | `apn_user` | `apnUser` | String | `""` |
| `apn_pass` | `apn_pass` | `apnPass` | String | `""` |
| `mqtt_broker` | `mqtt_broker` | `mqttBroker` | String | `""` |
| `mqtt_port` | `mqtt_port` | `mqttPort` | Int | `8883` (auto-selects plain TCP on `1883` vs TLS) |
| `mqtt_user` | `mqtt_user` | `mqttUser` | String | `""` |
| `mqtt_pass` | `mqtt_pass` | `mqttPass` | String | `""` |
| `wifi_ssid` | `wifi_ssid` | `wifiSsid` | String | `""` |
| `wifi_pass` | `wifi_pass` | `wifiPass` | String | `""` |
| `device_id` | `device_id` | `deviceId` | String | `<ChipID>` (12-char eFuse MAC hex) |
| `tank_r` | `tank_radius_cm` | `tankRadiusCm` | Float | `50.0` |
| `tank_l` | `tank_length_cm` | `tankLengthCm` | Float | `200.0` |
| `tank_h` | `tank_height_cm` | `tankHeightCm` | Float | `2.0 * tankRadiusCm` |
| `mount_off` | `mount_offset_cm`| `mountOffsetCm` | Float | `0.0` |
| `p_slope` | `press_slope` | `calibration.pressSlope` | Float | `1.0` |
| `p_offset` | `press_offset` | `calibration.pressOffset`| Float | `0.0` |
| `t_rref` | `temp_r_ref` | `calibration.tempRRef` | Float | `10000.0` |
| `t_vexc` | `temp_v_exc` | `calibration.tempVExc` | Float | `3.30` |
| `t_offset` | `temp_offset_c` | `calibration.tempOffsetC`| Float | `0.0` |
| `prop_frac` | `propane_fraction`| `propaneFraction` | Float | `0.60` |
| `s_axial` | `sensor_axial_cm` | `sensorAxialCm` | Float | `0.0` |
| `ref_dist` | `ref_distance_cm` | `refDistanceCm` | Float | `0.0` |
| `ota_hmac` | `ota_hmac_key` | `otaHmacKey` | String | `""` |
| `device_key` | `deviceKey` / `apikey` | `deviceKey` | String | Deterministic hardware UUID |
| `bind_token` | `bindToken` | `bindToken` | String | `""` |
| `sled_on` | `sledOnline` | `sledOnline` | Bool | `true` |
| `acct_bound` | `account_bound` | `accountBound` | Bool | `false` |
| `wifi_err` | `last_wifi_error` | `lastWifiError` | String | `""` |
| `provisioned` | - | `provisioned` | Bool | `false` |

---

## LED Indicators

Peripherals are signaled via `GpioIndicator` mapping active states to specific digital pulse cycles:

| Pulse Pattern | System State | Trigger Condition | Code Pattern |
|---|---|---|---|
| **Double Blink + Pause** | `QuickPairing` | Stage 1 Quick Pairing (BLE + SmartConfig) | `150ms ON / 150ms OFF × 2 + 1000ms OFF` |
| **Continuous Fast Blink** | `CompatibleAp` | Stage 2 SoftAP Captive Portal (`GLP-CONFIG-<DeviceID>`) | `250ms ON / 250ms OFF` |
| **Fast Blink** | `PROVISIONING` | Legacy provisioning portal active | `blink(100, 100, 3)` (100ms ON / 100ms OFF, 3 cycles) |
| **Slow Blink** | `CONNECTING` | Networking or MQTT handshake | `blink(500, 500, 1)` (500ms ON / 500ms OFF, 1 cycle) |
| **Solid ON** | `OPERATIONAL` | Normal operation (connected) | `digitalWrite(pin_, HIGH)` (GPIO high) |
| **Very Fast Blink**| `Anomaly` | Sensor discrepancy / invalid readings | `blink(50, 50, 6)` (50ms ON / 50ms OFF, 6 cycles) |
| **Long Double Flash**| `Error` | Hardware or connection failures | `blink(1000, 200, 2)` (1000ms ON / 200ms OFF, 2 cycles) |

---

## Installation & Build

Requires [PlatformIO Core](https://platformio.org/).

```bash
pio run                 # build (env: esp32-s3-n16r8)
pio run -t upload       # flash the ESP32-S3
pio device monitor      # serial monitor (115200 baud)
```

Board configuration (`platformio.ini`):

```ini
[env:esp32-s3-n16r8]
platform = espressif32
board = esp32-s3-devkitc-1
framework = arduino
board_upload.flash_size = 16MB
board_upload.maximum_size = 16777216
board_build.arduino.memory_type = qio_opi   ; QIO flash + octal PSRAM (R8)
board_build.partitions = partitions.csv      ; 16 MB: app0/app1 = 4 MB (OTA)
build_unflags = -std=gnu++11
build_flags   = -std=gnu++17 -DBOARD_HAS_PSRAM -DTINY_GSM_MODEM_SIM7600 -I src
```

**Dependencies** (`lib_deps`): `TinyGSM`, `TinyGPSPlus`,
[`ESP32_MQTTv5`](https://github.com/JorgeGBeltre/ESP32_MQTTv5) (`v1.0.10`),
[`MQTTOTAv5`](https://github.com/JorgeGBeltre/MQTTOTAv5) (`v1.0.6`), `ArduinoJson`,
`NimBLE-Arduino`, `ESPAsyncWebServer`, `AsyncTCP`.

### Host tests (Domain + Application)

The Domain and Application layers are pure C++17 and can be tested locally on a PC with **CMake + GoogleTest** (no hardware needed):

```bash
cmake -S . -B build -DHOST_BUILD=ON
cmake --build build
ctest --test-dir build --output-on-failure
```

Suites: `test_sensor_fusion`, `test_config_service`, `test_connectivity_service`,
`test_telemetry_service`, `test_firmware_controller`, `test_acoustic_model`,
`test_calibrating_sensor_reader`, `test_consumption_estimator`, `test_lpg_thermo`,
`test_sensor_calibrator`, `test_sensor_health`, `test_state_ekf`, `test_tank_geometry`,
`test_tilt_correction`.

---

## Project Structure

```text
GLP_Presure/
├── platformio.ini            # S3 board, dependencies, partitions config
├── partitions.csv            # 16 MB table (app0/app1 = 4 MB, OTA)
├── CMakeLists.txt            # Host build configuration (glp_core + tests)
├── README.md                 # Project documentation (this file)
├── src/
│   ├── Domain/               # Entities, interfaces, EKF/thermo logic (pure C++17)
│   ├── Application/          # Orchestration services, DTOs, controllers
│   ├── Infrastructure/       # Concrete HW drivers (NVS, BLE, WebServer, cellular, ADC)
│   └── Presentation/main.cpp # Setup & loop (Composition root / DI)
└── tests/                    # Host GoogleTest suite & unit test doubles
```

---

## Backend Implementation & Broker Compatibility

To ingest 2D EKF telemetry (`glp/telemetria/{device_id}`), calibrate tank geometry remotely, monitor seismic/tamper alarms, and dispatch signed `MQTTOTAv5` updates, deploy an MQTT 5.0 compliant broker or the unified full-stack VESIS IoT Platform:

- **[IoT.Api — Unified Backend & Embedded MQTT 5.0 Broker](https://github.com/JorgeGBeltre/IoT.Api)**: .NET 8 Clean Architecture backend featuring an in-process MQTT 3.1.1 / 5.0 broker (`:1883` / `:8883` TLS), native `GlpPressureProfile` (`liters_15c`, mass, autonomy prediction, `security_guard`, cellular LBS metadata), per-device `ApiKey` ACLs, cryptographic `unlink_proof`, and `HMAC-SHA256` chunked OTA (`ota/{device_id}`).
- **[IoT.Front — Web Administration Console](https://github.com/JorgeGBeltre/IoT.Front)**: React 18 + TypeScript console with Web Bluetooth (`GLP-<DeviceID>`) / SoftAP / LAN onboarding, EKF tank analytics, PostGIS maps, and OTA campaigns.
- **[IoT.App — Cross-Platform Mobile App](https://github.com/JorgeGBeltre/IoT.App)**: Flutter 3 (`Android` / `iOS`) app supporting 2-stage Quick Pairing (`BLE GATT` + `ESP-Touch SmartConfig` + `GLP-CONFIG-<DeviceID>` SoftAP), `AES-128-CBC` local LAN `/zeroconf/*` diagnostics, and live SignalR tank cards.
- **Standard MQTT 5.0 Brokers**: [Mosquitto](https://mosquitto.org/) 2.0+, [EMQX](https://www.emqx.com/) 5.0+, [HiveMQ Cloud](https://www.hivemq.com/), [AWS IoT Core](https://aws.amazon.com/iot-core/), and [Ruben890/Mqtt-Broker](https://github.com/Ruben890/Mqtt-Broker).

---

## License

Licensed under the **MIT License**. See [LICENSE](LICENSE) for details.

---

## Contact

Author: **Jorge Gaspar Beltre Rivera**  
Project: **LPG IoT Measurement System — ESP32-S3 firmware**

<p align="center">
  <a href="https://www.linkedin.com/in/jorge-gaspar-beltre-rivera/" target="_blank"><img src="https://user-images.githubusercontent.com/74038190/235294012-0a55e343-37ad-4b0f-924f-c8431d9d2483.gif" alt="LinkedIn" width="100"></a>
  <a href="https://github.com/JorgeGBeltre" target="_blank"><img src="https://user-images.githubusercontent.com/74038190/212257468-1e9a91f1-b626-4baa-b15d-5c385dfa7ed2.gif" alt="GitHub" width="100"></a>
  <a href="mailto:Jorgegaspar3021@gmail.com"><img src="https://user-images.githubusercontent.com/74038190/216122065-2f028bae-25d6-4a3c-bc9f-175394ed5011.png" alt="E-Mail" width="100"></a>

</p>

## Support

This project is developed independently. Even a small contribution helps me dedicate more time to development, testing, and releasing new features.


 <p align="center">
  <a href="https://www.paypal.com/donate/?hosted_button_id=2VLA8BWT967LU">
    <img src="https://www.paypalobjects.com/webstatic/icon/pp258.png"
         alt="Donate with PayPal"
         height="60">
  </a>
</p>
