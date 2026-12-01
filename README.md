# Smart Garage — โรงจอดรถอัจฉริยะ

IoT term project (2110575 IoT Systems and Digital Solutions, 2026/1).

- **Architecture diagram:** [docs/architecture.html](docs/architecture.html) (open in a browser) · [docs/architecture.md](docs/architecture.md)
- **Wiring, step by step:** [docs/wiring.md](docs/wiring.md)
- **Raspberry Pi setup, step by step:** [docs/pi-setup.md](docs/pi-setup.md)

```
iot/
├── sensor-node/            ESP32-S3 firmware (Arduino)
│   ├── sensor-node.ino
│   └── config.h            WiFi, MQTT host, pins, thresholds, optional parts
├── gateway/                runs on the Raspberry Pi 5
│   ├── server/             Express server + dashboard (Node.js)
│   ├── vision/             camera → YOLO (person/car), MJPEG stream, MPU-6050 door sensor (Python)
│   ├── mosquitto/          broker config
│   ├── systemd/            auto-start services
│   └── data/               created at runtime: garage.db, snapshots/ (no shared image file)
└── docs/
```

## Features → where they live

| # | Feature | How |
|---|---------|-----|
| 1 | See the parked car on the dashboard (live video + photo + parking session) | `vision.py` streams annotated MJPEG to the browser and publishes `{person,car}` on MQTT; when the ultrasonic distance settles below `PARKED_CM` the server pulls the current frame from `vision.py` and saves it in `snapshots/` |
| 2 | Garage conditions on the dashboard (temperature, humidity, tilt/vibration, brightness) | DHT22 + SW-520D → `garage/sensor/env` + `garage/sensor/tilt`, BH1750 on the Pi → `garage/gateway/lux` → InfluxDB/SQLite → live tiles + history charts |
| 3 | Anti-theft alert, garage open/close log | every door open/close is logged in กิจกรรมล่าสุด. If **ระบบกันขโมย** is on and the camera sees a person, the dashboard shows a red alert, a snapshot is saved and Gemini analyses the frame. The MPU-6050 on the door leaf also catches a forced door: servo says `closed` but the door is tilted past `DOOR_OPEN_DEG` → red alert + Gemini (always, armed or not) |
| 4 | LEDs that help you park without hitting the wall | runs locally on the ESP32: green > 15 cm, yellow 6–15 cm, blinking red < 6 cm (`config.h`) |
| 5 | Open/close the door from the dashboard | `POST /api/door` → `garage/cmd/door` → SG90 servo |
| 6 | Ceiling light turns on when the garage gets dark | BH1750 on the Pi → `garage/gateway/lux` → ESP32 decides: below `LUX_ON` → on, above `LUX_OFF` → off. Dashboard sends the mode `on` / `off` / `auto` on `garage/cmd/light` |

## MQTT topics (rubric 10)

| Topic | Direction | Payload | Purpose |
|-------|-----------|---------|---------|
| `garage/sensor/env` | ESP32 → server | `{"temp":28.4,"hum":61,"water":95}` every 5 s | temperature, humidity and flood level, stored as a time series |
| `garage/sensor/tilt` | ESP32 → server | `{"tilt":0}` (0 = normal, 1 = tilt/vibration detected) every 5 s | SW-520D switch → live tile, alert and history chart |
| `garage/sensor/distance` | ESP32 → server | `{"cm":12.3,"zone":"yellow"}` on change / 2 s | parking position → parked/empty detection, motion |
| `garage/sensor/door` | ESP32 → server | `{"state":"open"}` retained | door state (servo position) for the open/close log |
| `garage/sensor/actuators` | ESP32 → server | `{"door","light"}` retained | actual actuator state |
| `garage/sensor/status` | ESP32 → server | `online` / `offline` (LWT) | node health on the dashboard |
| `garage/gateway/vision` | vision.py → server | `{"person":false,"car":true,"fps":6.5}` | image-processing results drive parking log, light, anti-theft alert |
| `garage/gateway/door_angle` | vision.py → server | `{"angle":1.8,"gyro":0.6}` every 1 s and on change | MPU-6050 on the door → forced-door (break-in) detection |
| `garage/gateway/lux` | vision.py → server | `{"lux":35.2}` every 2 s | BH1750 light sensor → live brightness tile and history chart |
| `garage/gateway/status` | vision.py → server | `online` / `offline` (LWT) | camera health |
| `garage/cmd/door` | server → ESP32 | `open` / `close` | servo |
| `garage/cmd/light` | server → ESP32 | `on` / `off` / `auto` | light mode (auto = ESP32 follows lux) |
| `garage/gateway/lux` | Pi → ESP32 + server | `{"lux":35.2}` | BH1750 reading |

## Try it on a laptop first (no hardware)

```bash
cd gateway/server
npm install
cp .env.example .env          # then set MQTT_EMBEDDED=true and clear INFLUX_URL
npm start                     # http://localhost:3000
npm run simulate              # in a second terminal: fake ESP32 + camera
```

The simulator drives a car in and out every minute. Type `s` + Enter to trigger the SW-520D tilt/vibration state (0 → 1 → 0), `f` to force the door open (MPU-6050 tilts while the servo stays closed), or `p` to toggle "person seen" (turn ระบบกันขโมย on first to get the intrusion alert).

The simulator does not produce video, so the camera card shows "ไม่มีภาพจากกล้อง". To see a live picture without torch installed, run the vision service with detection off:

```bash
cd gateway/vision
python3 -m venv .venv && .venv/bin/pip install fastapi uvicorn opencv-python-headless paho-mqtt
.venv/bin/python vision.py --camera 0 --model none --no-mpu --no-bh1750   # http://localhost:8000
```

## Live video (vision → browser)

The vision service is a small **FastAPI** app on port 8000. It is the only thing that touches the camera:

| Endpoint | What it is |
|---|---|
| `GET :8000/stream` | MJPEG (`multipart/x-mixed-replace`) of the annotated frames — the dashboard plays this in an `<img>` tag, so the Express server is not in the video path |
| `GET :8000/snapshot.jpg` | The latest annotated frame; the Express server polls it and writes it to `data/snapshots/` when an event needs a photo |
| `GET :8000/health` | `{"person":false,"car":false,"fps":6.5,"camera":true,"uptime_s":42}` |
| `GET :8000/` | A bare page showing the stream (quick check on the Pi) |

Nothing is written to disk by the vision service any more; there is no shared `latest.jpg`. The server needs `VISION_URL` (default `http://127.0.0.1:8000`) and the browser needs to reach port 8000 on the Pi — that is `http://<pi-ip>:8000/stream` unless you set `VISION_PUBLIC_URL`.

If the stream cannot be opened (wrong port, firewall, camera service down) the dashboard falls back to polling `GET /camera/latest.jpg` once a second, which serves the last still the server received.

## Raspberry Pi 5 setup

```bash
# 1. system packages
sudo apt update
sudo apt install -y mosquitto mosquitto-clients i2c-tools python3-venv nodejs npm
sudo raspi-config                       # Interface Options → I2C → enable
sudo cp gateway/mosquitto/garage.conf /etc/mosquitto/conf.d/
sudo systemctl restart mosquitto

# 2. InfluxDB 2.x (time-series DB, rubric 12)
#    https://docs.influxdata.com/influxdb/v2/install/  (Linux arm64 / apt)
#    then:  influx setup --org garage --bucket garage --username admin --password <pw> --force
#           influx auth list            # copy the token into gateway/server/.env (INFLUX_TOKEN)

# 3. server
cd gateway/server && npm install && cp .env.example .env && nano .env   # GEMINI_API_KEY, INFLUX_TOKEN
npm start

# 4. vision (another terminal)
cd gateway/vision
python3 -m venv .venv --system-site-packages     # system-site-packages lets picamera2 work
.venv/bin/pip install -r requirements.txt
.venv/bin/python vision.py --camera 0            # or --camera picam
```

The first run downloads `yolo11n.pt` (~6 MB, needs internet). The service listens on **:8000** for the video stream — see [Live video](#live-video-vision--browser).

Auto-start on boot: copy `gateway/systemd/*.service` to `/etc/systemd/system/`, fix the paths/user, then `sudo systemctl enable --now garage-server garage-vision`.

Get a Gemini API key at https://aistudio.google.com/apikey. Without one, alerts still work, but you only get the template message and no AI analysis.

## ESP32 setup

1. Arduino IDE → Boards Manager → install **esp32** by Espressif. Board: **ESP32S3 Dev Module**, Flash Size **16MB**, PSRAM **OPI PSRAM** (the board is an ESP32-S3 N16R8). Plug into the **COM** USB port; if you use the native **USB** port, set **USB CDC On Boot → Enabled** so Serial Monitor works.
2. Library Manager → install **PubSubClient**, **ArduinoJson** (v7), **DHT sensor library** (+ Adafruit Unified Sensor), **Adafruit NeoPixel**, **ESP32Servo**.
3. Edit `sensor-node/config.h`: WiFi, `MQTT_HOST` = the Pi's IP (`hostname -I`), and set `USE_*` to 0 for parts you don't have.
4. Upload, then open Serial Monitor at 115200. You should see `[sensor] dist=… zone=… temp=…` every 2 s and `mqtt=ok`.
5. Type `door open` / `door close` and `light on` / `light off` in the Serial Monitor to test actuators without the server.

## Tuning

| Setting | Where | Meaning |
|---------|-------|---------|
| `YELLOW_CM`, `RED_CM` | `config.h` | parking LED zones |
| `PARKED_CM` | `.env` | the car counts as parked when it stays closer than this for 3 s. Must be below the empty-garage distance |
| `WATER_THRESHOLD`, `TEMP_HIGH_C` | `.env` | dashboard alerts and Gemini analysis. `tilt` has no threshold: any `1` from the SW-520D raises the alert |
| `LUX_ON`, `LUX_OFF` | `config.h` | auto ceiling light on the ESP32: on below `LUX_ON`, off above `LUX_OFF` (BH1750 lux from the Pi) |
| `DOOR_OPEN_DEG`, `DOOR_GRACE_S` | `.env` | forced-door detection (MPU-6050) |
| `MPU_AXIS`, `MPU_ADDR` | vision env / `--mpu-axis`, `--mpu-addr` | which board axis points down when the door is closed; I2C address |
| `--imgsz`, `--conf` | `vision.py` | speed vs accuracy on the Pi |
| `--stream-width`, `--jpeg-quality`, `--max-fps` | `vision.py` | video bandwidth (default 960 px, q72, 15 fps) |
| `--model` | `vision.py` | `yolo11n.pt` by default; `.onnx` exports are supported |

If detection is slow, lower `--imgsz` (320) or raise `--conf`. If the camera sees the car only at an angle, mount it facing the parking spot.

### Changing the model

`--model` accepts any Ultralytics weights or export, so trying another one is a flag, not a code change:

```bash
python vision.py --camera 0 --model yolov8n.pt        # same size class as 11n
python vision.py --camera 0 --model yolo11n.onnx      # ONNX runtime, faster on a Pi CPU
python vision.py --camera 0 --model none              # no detection: stream only (no torch needed)
```

To use ONNX, export once on a laptop (needs torch + internet), copy the file next to `vision.py` on the Pi, and `pip install onnxruntime` there:

```bash
yolo export model=yolo11n.pt format=onnx imgsz=320 simplify=True
```

A **toy car** is not a COCO class: the detector was trained on real cars, so a small plastic car often scores below the threshold. Options, cheapest first: lower `--conf 0.25`, move the camera closer (the toy fills more of the frame), or fine-tune YOLO on ~50–100 photos of your own car/person and pass the result as `--model best.pt`.

## Evaluation (rubric 9)

1. Take ~30–50 photos with the real camera: different plates, distances, angles and lighting, plus some empty-garage photos.
2. Put them in `dataset/` with a `labels.csv`:
   ```csv
   filename,plate
   img001.jpg,กข 2342
   img002.jpg,1กข 234
   empty01.jpg,
   ```
3. `pip install easyocr pillow` (only for the evaluation script), then `python evaluate.py dataset/ --out eval_out/`
4. Use `eval_out/summary.json` for the numbers slide (detection FPS, end-to-end FPS, car detection rate, plate exact-match accuracy, character accuracy), and `eval_out/success/` + `eval_out/failure/` for the qualitative slide (every failure is labelled with its reason).

The live FPS on the Pi is also shown on the dashboard (กล้อง pill) and drawn on the camera frame.

## Dashboard API

| Method | Path | Body |
|--------|------|------|
| GET | `/api/state` | live state |
| GET | `/api/events?limit=30` | activity log |
| GET | `/api/sessions` | parking history |
| GET | `/api/readings?minutes=60` | history (from InfluxDB or SQLite) |
| GET | `/api/stream` | Server-Sent Events: `state`, `event` |
| POST | `/api/door` | `{"action":"open"\|"close"}` |
| POST | `/api/light` | `{"mode":"auto"\|"on"\|"off"}` |
| POST | `/api/alarm/arm` | `{"armed":true}` |
| POST | `/api/alarm/ack` | (clears the red alert banner) |
| POST | `/api/ai` | `{"enabled":false}` (stop sending requests to Gemini) |

Set `DASHBOARD_USER` / `DASHBOARD_PASS` in `.env` to put the dashboard behind a password.

### Alert sound

The **เสียงแจ้งเตือน** card in the controls row has a **เปิดเสียง** button. Once it is on, every new alert
(any `critical` event: intrusion, forced door, tilt/vibration, temperature, ...) plays a short "ตื้ด" in the
browser, and pressing the button while an alert is already up plays a confirmation tone. The sound is synthesised
with the Web Audio API, so there is no audio file to serve.

The button is opt-in because browsers block audio until the page has been clicked, and the choice is remembered
in `localStorage` (`garage-sound`). Alerts are throttled to one tone per 1.2 s, so a burst of events does not turn
into a machine gun. Nothing changes on the server side: the beep is decided in `public/app.js` from the
`event`/`state` SSE messages.

### AI analysis (Gemini)

The **ผู้ช่วย AI (Gemini)** card in the controls row switches the anomaly analysis on and off. Turning it off
stops all requests to the Gemini API (`POST /api/ai` → `settings.aiEnabled` in SQLite): alerts, snapshots and the
red banner still work, they just keep the template message and no `ai_message`. The choice survives a restart.
