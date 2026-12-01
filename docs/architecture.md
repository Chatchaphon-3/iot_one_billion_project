# Smart Garage · โรงจอดรถอัจฉริยะ: Architecture

Which sensor or actuator is wired to which board (ESP32-S3 sensor node vs Raspberry Pi 5 gateway), and how data flows between them. The full visual version is [`architecture.html`](architecture.html).

```mermaid
flowchart LR
  %% ---------- ESP32-S3 sensor node ----------
  subgraph SENS["Sensors on ESP32 (input)"]
    direction TB
    US(["HC-SR04 ultrasonic<br/>distance car → wall"])
    DHT(["DHT22<br/>temp + humidity"])
    SW(["SW-520D tilt / vibration<br/>digital DO · 0 / 1"])
    WL(["Water level<br/>analog"])
  end

  subgraph ACT["Actuators on ESP32 (output)"]
    direction TB
    LED[/"WS2812B RGB LED ×3<br/>green OK · yellow close · red STOP"/]
    SERVO[/"SG90 micro servo – garage door<br/>door state = servo position<br/>OPTIONAL · not available yet"/]
    RELAY[/"Relay → ceiling light<br/>OPTIONAL · not available yet"/]
  end

  subgraph ESP["ESP32-S3 N16R8 · Sensor node (DevKitC-1, Arduino C++, WiFi, MQTT client)"]
    ESPMCU["ESP32-S3<br/>local logic: distance → LED colour<br/>(works without the network)"]
  end

  US -- "TRIG GPIO6 · ECHO GPIO7 (5V→3.3V divider)" --- ESPMCU
  DHT -- "GPIO15" --- ESPMCU
  SW -- "GPIO4 (digital)" --- ESPMCU
  WL -- "GPIO5 (ADC1)" --- ESPMCU
  ESPMCU -- "GPIO16 data" --- LED
  ESPMCU -. "GPIO17" .- SERVO
  ESPMCU -. "GPIO18" .- RELAY

  %% ---------- Raspberry Pi 5 gateway ----------
  subgraph PI["Raspberry Pi 5 · Gateway node"]
    direction TB
    BROKER{{"Mosquitto MQTT broker<br/>port 1883"}}
    VIS["vision.py (Python, FastAPI)<br/>OpenCV + YOLO person/car<br/>MJPEG + still frames on :8000<br/>MPU-6050 door + BH1750 light"]
    DATA[["data/ folder<br/>snapshots · garage.db"]]
    EXP["Express.js server (Node)<br/>REST + SSE dashboard<br/>rules: auto light, parking sessions,<br/>intrusion alert (armed + person), threshold alerts"]
    INFLUX[("InfluxDB 2.x<br/>measurement garage_env<br/>temp, hum, tilt, water, lux")]
    SQL[("SQLite garage.db<br/>events, parking sessions, settings")]
  end

  BH(["MPU-6050 on the door<br/>I2C 0x68"])
  LUX(["BH1750 light sensor<br/>I2C 0x23"])
  CAM(["USB webcam / Pi Camera"])
  GEM>"Gemini API (cloud)<br/>anomaly analysis + camera frame"]
  WEB["Dashboard in phone / PC browser<br/>live camera + parking photo, temp · humidity · tilt · lux,<br/>live + history charts, door buttons,<br/>activity log, intrusion alert banner"]

  BH -- "SDA GPIO2 (pin 3) · SCL GPIO3 (pin 5) · 3.3V pin 1 · GND pin 6" --- VIS
  LUX -- "SDA GPIO18 (pin 12) · SCL GPIO17 (pin 11) · software I2C bus 3" --- VIS
  CAM -- "USB / CSI" --- VIS

  %% ---------- MQTT ----------
  ESPMCU == "UPLINK<br/>garage/sensor/env {temp,hum,water}<br/>garage/sensor/tilt {tilt}<br/>garage/sensor/distance {cm,zone}<br/>garage/sensor/door {state} (servo position)<br/>garage/sensor/actuators {door,light}<br/>garage/sensor/status (LWT)" ==> BROKER
  BROKER -. "COMMANDS<br/>garage/cmd/door open#124;close<br/>garage/cmd/light on#124;off" .-> ESPMCU
  VIS == "garage/gateway/vision {person,car}<br/>garage/gateway/door_angle {angle,gyro}<br/>garage/gateway/lux {lux}<br/>garage/gateway/status" ==> BROKER
  BROKER == "subscribe garage/sensor/* + garage/gateway/*" ==> EXP
  EXP -. "publish garage/cmd/*" .-> BROKER

  %% ---------- storage, cloud, browser ----------
  VIS -. "GET /snapshot.jpg (still, 1/s)" .-> EXP
  EXP -- "writes" --> DATA
  VIS == "MJPEG /stream<br/>(video goes straight to the browser)" ==> WEB
  EXP <-- "readings / history queries" --> INFLUX
  EXP <-- "events, sessions, settings" --> SQL
  EXP <-- "HTTPS" --> GEM
  EXP <-- "REST + SSE" --> WEB

  classDef sensor fill:#e1f3ef,stroke:#0d8577,color:#0b3d37,stroke-width:1.5px
  classDef actuator fill:#fcecd9,stroke:#bf5a08,color:#4a2503,stroke-width:1.5px
  classDef optional fill:#fcecd9,stroke:#bf5a08,color:#4a2503,stroke-width:1.5px,stroke-dasharray:6 4
  classDef board fill:#edf0f5,stroke:#3a4962,color:#1c2330
  classDef svc fill:#ffffff,stroke:#3a4962,color:#1c2330
  classDef broker fill:#ece8fd,stroke:#6446d6,color:#2a1d6b
  classDef cloud fill:#e5eefc,stroke:#2a68cc,color:#123569
  class US,DHT,SW,WL,BH,LUX,CAM sensor
  class LED actuator
  class SERVO,RELAY optional
  class ESPMCU board
  class VIS,DATA,EXP,INFLUX,SQL svc
  class BROKER broker
  class GEM,WEB cloud
```

Legend: rounded teal nodes = sensors, orange parallelograms = actuators, dashed orange = optional (servo and relay hardware not available yet). Thick arrows = MQTT uplink, dotted arrows = MQTT commands to the ESP32. There is no door sensor: `garage/sensor/door` reports the servo's commanded position. All ESP32-S3 signal and power pins (3V3, 5V, GND) are on the left header J1, so one breadboard row is enough. GPIO8–14 are spare.

## Wiring table · ตารางการต่อสาย

All ESP32-S3 signal and power pins (3V3, 5V, GND) are on the left header J1, so one breadboard row is enough. Step-by-step build guide with resistors, dividers and a test for each part: [wiring.md](wiring.md)

| Component | Board | Pin | Type | Status |
|---|---|---|---|---|
| HC-SR04 ultrasonic: TRIG | ESP32-S3 sensor node | `GPIO6` | Sensor | Core · available |
| HC-SR04 ultrasonic: ECHO (via 5V→3.3V divider) | ESP32-S3 sensor node | `GPIO7` | Sensor | Core · available |
| DHT22 temp & humidity (digital) | ESP32-S3 sensor node | `GPIO15` | Sensor | Core · available |
| SW-520D tilt/vibration switch, DO (digital, no divider) | ESP32-S3 sensor node | `GPIO4` | Sensor | Core · available |
| Water level sensor (analog) | ESP32-S3 sensor node | `GPIO5` (ADC1_CH4) | Sensor | Core · available |
| WS2812B RGB LED ×3 (parking aid) | ESP32-S3 sensor node | `GPIO16` (data) | Actuator | Core · available |
| SG90 micro servo (garage door) | ESP32-S3 sensor node | `GPIO17` | Actuator | Optional · not available yet |
| Relay → ceiling light | ESP32-S3 sensor node | `GPIO18` | Actuator | Optional · not available yet |
| MPU-6050 accel/gyro on the door (I2C 0x68) | Raspberry Pi 5 gateway | SDA `GPIO2` (pin 3), SCL `GPIO3` (pin 5), 3.3V pin 1, GND pin 6 | Sensor | Core · available |
| BH1750 light sensor (I2C 0x23) | Raspberry Pi 5 gateway | SDA `GPIO18` (pin 12), SCL `GPIO17` (pin 11), 3.3V pin 17, GND pin 14 — software I2C bus 3 | Sensor | Core · available |
| USB webcam / Pi Camera | Raspberry Pi 5 gateway | USB port / CSI connector | Sensor (camera) | Core · available |

## MQTT topics

| Direction | Topic | Payload |
|---|---|---|
| ESP32 → gateway | `garage/sensor/env` | `{temp,hum,water}` |
| ESP32 → gateway | `garage/sensor/tilt` | `{tilt}`: `0` = normal, `1` = tilt/vibration (SW-520D) |
| ESP32 → gateway | `garage/sensor/distance` | `{cm,zone}` |
| ESP32 → gateway | `garage/sensor/door` | `{state}`: `open` \| `closed` (servo position) |
| ESP32 → gateway | `garage/sensor/actuators` | `{door,light}` |
| ESP32 → gateway | `garage/sensor/status` | LWT online/offline |
| vision.py → server | `garage/gateway/vision` | `{person,car,fps}` |
| vision.py → server | `garage/gateway/door_angle` | `{angle, gyro}` |
| vision.py → server | `garage/gateway/lux` | `{lux}` (BH1750, every 2 s) |
| vision.py → server | `garage/gateway/status` | status |
| server → ESP32 | `garage/cmd/door` | `open` \| `close` |
| server → ESP32 | `garage/cmd/light` | `on` \| `off` |

## Features · ฟีเจอร์

1. See the parked car on the dashboard: live camera and a photo of the parking moment (ดูสถานะรถที่จอดใน dashboard ได้: ภาพจากกล้อง, รูปตอนจอด). Camera → vision.py (MJPEG `/stream` for the live view + `garage/gateway/vision` on MQTT) → Express (parking session in SQLite; it pulls `/snapshot.jpg` and saves it in `data/snapshots/`) → SSE → browser.
2. Garage conditions on the dashboard: humidity, temperature, tilt/vibration and light level (เก็บค่าสภาพอากาศในโรงรถแสดงใน dashboard). DHT22 + SW-520D (+ water) → `garage/sensor/env` + `garage/sensor/tilt`, BH1750 → `garage/gateway/lux` → Express → InfluxDB `garage_env` → live values + history charts.
3. Anti-theft: camera intrusion alert (แจ้งเตือนกันขโมยเปิดปิดโรงรถ). When ระบบกันขโมย is armed and YOLO sees a person (`garage/gateway/vision`), Express raises a critical "ขโมยเข้า" alert (red dashboard banner), saves a snapshot and has Gemini analyse the frame. Every door open/close from the dashboard is logged in the activity feed.
4. LED signals that help you park without hitting the wall (แสดงสัญญาณไฟช่วยจอดไม่ให้ชนผนัง). HC-SR04 → ESP32 local logic → WS2812B green / yellow / red (works offline).
5. Open/close the door from the dashboard (สั่งเปิดปิดประตูใน dashboard). Button → REST → Express → `garage/cmd/door` → SG90 servo (optional). The servo position comes back on `garage/sensor/door`.
6. Ceiling light turns on automatically when a person or car comes in (เปิดไฟอัตโนมัติเมื่อมี คน/รถ เข้า). `garage/gateway/vision` → Express rule → `garage/cmd/light on` → relay (optional).

## Rubric coverage · เกณฑ์การให้คะแนน

| Requirement | How Smart Garage meets it |
|---|---|
| ≥ 5 sensor types | 7 types: ultrasonic HC-SR04, DHT22, SW-520D, water level (ESP32); MPU-6050, BH1750, camera (Pi) |
| I2C sensor | MPU-6050 (I2C 0x68) and BH1750 (I2C 0x23) on the Raspberry Pi 5 |
| ≥ 2 sensors on the sensor node | ESP32: HC-SR04, DHT22, SW-520D, water level |
| ≥ 2 sensors on the gateway | Raspberry Pi 5: MPU-6050, BH1750 + camera |
| Actuators (incl. motor) | WS2812B LEDs, SG90 servo (the motor; recommended so the motor requirement is clearly met), relay → ceiling light |
| Camera | USB webcam or Pi Camera (CSI) on the Pi |
| Image processing / detection | `vision.py`: OpenCV + YOLO (person / car) |
| AI service | Gemini API: anomaly analysis with a camera frame |
| Image output changes system behaviour | Car → parking log / session + snapshot; person → ceiling light on, intrusion alert "ขโมยเข้า" (when armed) |
| MQTT with ≥ 3 topics | 12 topics: 6 × `garage/sensor/*`, 4 × `garage/gateway/*`, 2 × `garage/cmd/*` on Mosquitto :1883 |
| On-premise server | Express.js on the Raspberry Pi 5 |
| Time-series database | InfluxDB 2.x, measurement `garage_env` (temp, hum, tilt, water, lux) |
| Dashboard: real-time + history | Live updates over SSE + history charts read from InfluxDB |
