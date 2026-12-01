# Project context: Smart Garage (โรงจอดรถอัจฉริยะ)

A handoff note for teammates and AI assistants. It covers what this project is, the decisions already made, and what is still open.
For setup and usage see [README.md](README.md). For hardware see [docs/architecture.html](docs/architecture.html) and [docs/wiring.md](docs/wiring.md).

## Course

- **2110575 IoT Systems and Digital Solutions, 2026/1.** Term project, 25 points. The rubric is `IoT_Project___Metric_2026_1_*.pdf` in this folder.
- **Deadline:** the slides and the ~5 min video are due on myCourseVille by **9:00 a.m. Dec 2, 2026**.
- The original plan is in `Screenshot 2026-11-29 115836.png`: the features, the 3D model sketch and the dashboard mockup.

## Features

1. See the parked car on the dashboard: live camera and a photo of the parking moment (plate reading was removed)
2. Garage conditions on the dashboard: temperature, humidity, tilt/vibration
3. Anti-theft alert, plus a log of every time the garage door opens or closes
4. Parking LEDs that help you avoid hitting the wall (green / yellow / red)
5. Open/close the door from the dashboard
6. Ceiling light turns on automatically when a person or car enters and the garage is dark

## Hardware: which part goes on which board

**ESP32-S3 N16R8 (sensor node)**, ESP32-S3-DevKitC-1 layout. Firmware in `sensor-node/`, pins in `config.h`. Every pin, including 3V3, 5V and GND, is on **one side** of the board (the 3V3 / RST / 5V header), because only one row of pins can be reached on the breadboard.

| Part | Type | Pin |
|---|---|---|
| SW-520D tilt/vibration switch | sensor | GPIO4 (digital DO, no divider) |
| Water level | sensor | GPIO5 (ADC1) |
| HC-SR04 ultrasonic | sensor | TRIG GPIO6, ECHO GPIO7 (1k/2k divider, or one series resistor) |
| DHT22 | sensor | GPIO15 (10k pull-up, optional on 3-pin modules) |
| WS2812B × 3 | actuator | GPIO16 (330 Ω, optional) |
| SG90 servo (door) | actuator | GPIO17 |
| Relay → ceiling light | actuator | GPIO18 (active-LOW) |

Don't use these on the S3: GPIO26–37 (flash + octal PSRAM), 0/3/45/46 (boot strapping), 19/20 (native USB), 43/44 (UART). Analog only works on ADC1 (GPIO1–10) while WiFi is on.

**Raspberry Pi 5 (gateway)**

| Part | Type | Connection |
|---|---|---|
| MPU-6050 (GY-521) on the door leaf | sensor (I2C, 0x68) | SDA pin 3, SCL pin 5, 3V3 pin 1, GND pin 6 |
| BH1750 light sensor | sensor (I2C, 0x23) | SDA GPIO18 (pin 12), SCL GPIO17 (pin 11), 3V3 pin 17, GND pin 14 — software I2C bus 3 |
| USB webcam or Pi Camera | sensor | USB / CSI |

Parts list for the resistors: 1 × 330 Ω, 1 × 1 kΩ, 1 × 2 kΩ, 1 × 10 kΩ, plus one 470–1000 µF capacitor at the LEDs. The user currently has only **one resistor**: it goes in series on ECHO; the 330 Ω and the DHT pull-up are skipped. The SW-520D replaces the MQ-2 and needs **no divider and no warm-up** (it is a dry-contact switch / 3.3 V module), so the 10k/20k pair is no longer used.

## Software on the Pi

- **Mosquitto**: MQTT broker on port 1883.
- **`gateway/vision/vision.py`**: camera → YOLO (yolo11n, person/car), served as **FastAPI** on port 8000: `/stream` (MJPEG, the dashboard plays it directly), `/snapshot.jpg` (still for event photos), `/health`. It also reads the MPU-6050 on the door (`garage/gateway/door_angle`); the server flags a break-in when the servo says closed but the door is tilted open. It reads the BH1750 light sensor on a software I2C bus and publishes `garage/gateway/lux`. No plate reading, and it writes nothing to disk.
- **`gateway/server/`**: Express (Node 20+), the main server. It runs the automation rules (`src/logic.js`), the live dashboard (`public/`, Server-Sent Events), SQLite (events, parking sessions, settings), InfluxDB 2.x (sensor time series, `src/tsdb.js`, falls back to SQLite if not configured) and Gemini (`src/gemini.js`, Thai anomaly analysis with the snapshot).
- **`gateway/vision/evaluate.py` + `plate.py`**: offline FPS and plate-OCR accuracy test, left over from the removed plate reader. It needs `pip install easyocr pillow`. For rubric 9 it could be changed to measure person/car detection accuracy instead.
- **`docs/pi-setup.md`**: step-by-step Raspberry Pi setup (written by Jirayut).
- **Ports on the Pi:** 1883 MQTT, 3000 Express + dashboard, 8000 vision MJPEG, 8086 InfluxDB.

## MQTT topics

| Topic | From → to | Purpose |
|---|---|---|
| `garage/sensor/env` | ESP32 → server | temp, hum, water every 5 s |
| `garage/sensor/tilt` | ESP32 → server | `{tilt}`: 0 = normal, 1 = tilt/vibration detected (SW-520D) |
| `garage/sensor/distance` | ESP32 → server | `{cm, zone}`: parked/empty detection |
| `garage/sensor/door` | ESP32 → server | door state = **servo position** (there is no door sensor) |
| `garage/sensor/actuators` | ESP32 → server | `{door, light}` |
| `garage/sensor/status` | ESP32 → server | online/offline (LWT) |
| `garage/gateway/vision` | vision.py → server | `{person, car, fps}` |
| `garage/gateway/door_angle` | vision.py → server | MPU-6050 door angle + gyro rate |
| `garage/gateway/lux` | vision.py → server | `{lux}` from the BH1750 every 2 s |
| `garage/gateway/status` | vision.py → server | online/offline (LWT) |
| `garage/cmd/door` | server → ESP32 | open / close |
| `garage/cmd/light` | server → ESP32 | on / off |

## Decisions already made

- **Removed the reed switch and the buzzer** at the user's request. As a result:
  - The door state is the servo's commanded position, so a forced door can't be detected.
  - Anti-theft is **camera-based**: when the system is armed and YOLO sees a person, the dashboard shows a red "ขโมยเข้า" banner (acknowledged with "รับทราบ"), a snapshot is saved and Gemini analyses it.
  - There is no physical alarm, and no alert while the gateway is offline.
- **The smoke sensor is gone.** The MQ-2 was replaced by an **SW-520D tilt/vibration switch** at the user's request (Nov 30). The gateway reads it on `garage/sensor/tilt` as `{tilt: 0|1}` and shows a tile, a `garage_env` history series and a critical alert (red banner + snapshot + Gemini) while it reads 1. The MQ-2 threshold, `SMOKE_THRESHOLD` and the `smoke` column are removed.
- **The sensor-node sketch was intentionally not edited** in that change: it still reads GPIO4 and publishes the old `garage/sensor/env` payload with a `smoke` field. The gateway ignores that field and waits for `garage/sensor/tilt`, so the firmware has to publish it for the SW-520D tile to show data (tracked in Open items).
- **Removed the exhaust fan** (crossed out in the original plan).
- **BH1750 is back (Dec 1)** on the Pi's software I2C bus 3, next to the MPU-6050. It publishes `garage/gateway/lux`; the dashboard shows a ความสว่าง (BH1750) tile, a history chart and a table column. The auto-light rule still turns on for any motion and does not check darkness, because the BH1750 is display-only.
- **Added InfluxDB** because rubric item 12 asks for a *time-series* DB. SQLite is kept for events and sessions.
- **The parking LEDs run locally on the ESP32** so they react instantly even when offline. The server decides parked/empty from the distance (under `PARKED_CM` for 3 s).
- **Licence-plate reading removed** (Jirayut, commit 67e8666): `vision.py` only detects people and cars. The server and dashboard still accept an optional `plate` field, so the ทะเบียน row just shows "–".
- **Gemini model** comes from `GEMINI_MODEL` in `.env` (default `gemini-3.8-flash`). Without a key, alerts still work with template messages.
- **The dashboard UI is in Thai**, to match the mockup.
- **Dashboard alert sound** (Nov 30): the controls row has a **เสียงแจ้งเตือน → เปิดเสียง** button. When it is on, a new `critical` event plays a short Web Audio "ตื้ด" (no audio file, no server change); the preference is remembered in `localStorage`. It is opt-in because browsers block audio until a click.
- **Video is streamed, not shared through a file** (decision after the plate removal): the vision service owns the camera and serves annotated MJPEG on `:8000`; the browser opens that URL directly, so Express is not in the video path. For photos the server polls `VISION_URL/snapshot.jpg` once a second into memory and copies that buffer into `data/snapshots/` when an event needs one. The old `gateway/data/latest.jpg` handoff is gone. `GET /camera/latest.jpg` still exists as the dashboard's fallback (last still in memory).

## Rubric coverage

| # | Requirement | Covered by |
|---|---|---|
| 1 | ≥ 5 sensor types | ultrasonic, DHT22, SW-520D, water level, MPU-6050, BH1750, camera (7) |
| 2 | ≥ 1 I2C | MPU-6050 and BH1750 on the Pi |
| 3 / 4 | ≥ 2 sensors on the sensor node / ≥ 2 on the gateway | 4 on the ESP32 / MPU-6050 + BH1750 + camera on the Pi |
| 5 | ≥ 1 actuator (motor, pump) | SG90 servo (motor), relay, LEDs |
| 6–7 | camera, CV/object detection, AI service | YOLO person/car detection, Gemini |
| 8 | image output changes system behaviour | car → parking session + snapshot, person → ceiling light and intrusion alert |
| 9 | quantitative + qualitative evaluation | FPS is live on the dashboard; accuracy needs a labelled photo set (`evaluate.py` currently scores plates, so adapt it to person/car) |
| 10 | MQTT, ≥ 3 topics with explained purposes | 12 topics, table above |
| 11 | on-prem server | Express on the Pi |
| 12 | time-series DB | InfluxDB |
| 13 | dashboard with real-time + history | SSE live tiles + history charts (1 h / 6 h / 24 h) |
| 14–15 | slides, video | **not done** |

## Status

**Tested on a laptop with the simulator** (`npm run simulate` plus `MQTT_EMBEDDED=true`): parking detection, the auto light, door commands, tilt alerts, the camera intrusion alert and acknowledging it, the history charts, and the InfluxDB write/query path (against a mocked database).

- 2026-11-29: tested against a **real InfluxDB 2.7 in Docker** (setup in [docs/backend.md](docs/backend.md)): points are written to `garage_env` and `/api/readings` is served from InfluxDB.
- 2026-11-29: `better-sqlite3` bumped to v12, because v11 has no prebuilt binary for Node 24 (it would need Visual Studio to compile). v12 still supports Node 20+, so the Pi is fine.
- 2026-11-29: dashboard gained a parking history card (`/api/sessions`), a door/alert filter on the activity list (feature 3 log), a "connection lost" banner, and error toasts when a command fails. API reference for frontend work: [docs/backend.md](docs/backend.md).
- 2026-12-01: the dashboard shows the BH1750 brightness (tile `ความสว่าง (BH1750)`, history chart, table column). The value is stored in `garage_env` as `lux`; the simulator now publishes it too (12 lx off / ~320 lx on).

**Not tested yet:**
- The vision stream on real hardware. It was tested on a laptop with a recorded clip and `--model none` (MJPEG at 15 fps, ~0.6 Mbps at 640 px) and the server side was tested against a stand-in vision service: still pulled into memory → parked event → `snapshots/<ts>.jpg` written.
- The ESP32 firmware hasn't been compiled. Libraries: PubSubClient, ArduinoJson v7, DHT sensor library, Adafruit NeoPixel, ESP32Servo.
- `vision.py` hasn't run on real hardware, because PyTorch isn't installed on the dev laptop.
- Nothing has been tested on the Pi yet.

## Open items

- [ ] **GitHub:** `origin` = https://github.com/Chatchaphon-3/iot_one_billion_project.git. The first commit and Jirayut's changes are on GitHub and merged locally. Pushing the local commits (pin remap, context.md) needs `gh auth login` + `gh auth setup-git`, and the account `Peerav` needs collaborator access.
  - The repo has `http.sslBackend=schannel` set locally, because the network's SSL inspection breaks git's default certificate list.
- [ ] Confirm the SG90 servo and relay are bought. The diagram still marks them "optional / not available yet", and the servo is the "motor" for rubric item 5.
- [ ] Wire and test each part following `docs/wiring.md`. Tune `PARKED_CM`, `DOOR_OPEN_DEG`, `MPU_AXIS`, `YELLOW_CM` and `RED_CM` on the real model.
- [ ] Update the sensor-node sketch to read the SW-520D and publish `garage/sensor/tilt` (`{"tilt":0|1}`). The gateway is already listening; without that publish the tilt tile stays `–`.
- [ ] Install InfluxDB on the Pi, get a Gemini API key, and fill in `gateway/server/.env`.
- [ ] Rubric 9 evaluation: collect labelled photos (person / car / empty), measure detection accuracy and FPS, and pick success/failure examples for the slides.
- [ ] Decide the detector for the demo: `yolo11n.pt` at 320 px is the default; try a YOLO `.onnx` export (and `onnxruntime` on the Pi) if FPS is too low. A **toy car** may fall under the confidence threshold because COCO "car" means real cars — lower `--conf` or fine-tune on own photos.
- [ ] Slides: objectives + 2–3 SDGs, architecture, inputs/outputs, strengths and limitations, comparison with commercial products.
- [ ] Record the ~5 min video.

## Conventions

- Keep pins identical in `sensor-node/config.h`, `docs/wiring.md` and `docs/architecture.*`.
- Keep topic names identical in `gateway/server/src/config.js` (`TOPICS`), the firmware, `vision.py` and the README.
- Never commit `.env`, real WiFi passwords in `config.h`, `gateway/data/`, or model weights (`*.pt`). `.gitignore` already excludes these except `config.h`.
