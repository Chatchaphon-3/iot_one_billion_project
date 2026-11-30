# Raspberry Pi 5 setup · ตั้งค่า gateway

คู่มือทีละขั้นสำหรับเครื่อง Pi 5 ที่ทำหน้าที่เป็น **gateway**: Mosquitto (MQTT broker),
Express server + dashboard (Node.js), และ `vision.py` (YOLO person/car + MPU-6050 ที่ประตู)

> อ่านคู่กับ [wiring.md](wiring.md) สำหรับการต่อสาย และ [architecture.md](architecture.md) สำหรับภาพรวมระบบ
> ใช้เวลาประมาณ 40–60 นาที (ไม่รวมเวลาโหลด torch)

---

## 0. ของที่ต้องมี

| ของ | หมายเหตุ |
|---|---|
| Raspberry Pi 5 (2 GB ขึ้นไป) + PSU อย่างเป็นทางการ | 5V/5A; adapter อ่อนทำให้ throttle |
| microSD 32 GB (หรือ SSD/NVMe) | class 10 ขึ้นไป |
| การ์ด/สายกล้อง | USB webcam **หรือ** Pi Camera + สาย 22-pin (ฝั่ง Pi 5) |
| MPU-6050 (GY-521) module | VCC / GND / SDA / SCL ติดที่บานประตู |
| เน็ต (LAN หรือ WiFi) | ต้องมีตอนติดตั้งและตอนโหลดโมเดลครั้งแรก |
| ใจเย็น | `pip install` บน Pi ใช้เวลาเป็นสิบนาที |

---

## 1. Flash OS + บูตครั้งแรก

ใช้ **Raspberry Pi Imager**:

1. Choose OS → **Raspberry Pi OS (64-bit), Bookworm** — *ต้อง 64-bit* เพราะ wheel ของ
   `torch` ไม่มีให้ ARM 32-bit
2. กดไอคอนฟันเฟือง (⚙) เพื่อตั้งค่าล่วงหน้า: hostname `garage`, username `pi`, เปิด SSH, ใส่ WiFi
3. เขียนลงการ์ด → เสียบ → บูต → `ssh pi@garage.local`

```bash
sudo apt update && sudo apt full-upgrade -y
sudo timedatectl set-timezone Asia/Bangkok     # ให้เวลาใน log/DB ตรง
hostname -I                                    # จด IP ไว้ใส่ ESP32 (MQTT_HOST)
```

แนะนำให้ไปตั้ง **static IP / DHCP reservation** ในเราเตอร์ด้วย เพราะ ESP32 ใน
`sensor-node/config.h` ต้องชี้ `MQTT_HOST` มาที่ IP นี้แบบตายตัว

---

## 2. เปิด I2C (สำหรับ MPU-6050)

```bash
sudo apt install -y i2c-tools
sudo raspi-config nonint do_i2c 0        # 0 = เปิด
# ต่อสาย MPU-6050 ก่อน แล้วค่อยตรวจ:
i2cdetect -y 1
```

ต้องเห็น `68` ในตาราง ต่อสายตาม [wiring.md](wiring.md#step-9--raspberry-pi-5-mpu-6050-door-sensor-i2c) (มีวิธีติดบนประตูและสคริปต์เช็คมุมด้วย):

| MPU-6050 (GY-521) | Pi 5 header |
|---|---|
| VCC | pin 1 (3V3) |
| GND | pin 6 (GND) |
| SDA | pin 3 (GPIO2) |
| SCL | pin 5 (GPIO3) |
| AD0, XDA, XCL, INT | ไม่ต่อ (AD0 ลอย/GND = 0x68) |

ไม่เห็น `0x68` → สาย SDA/SCL สลับกัน, I2C ยังไม่เปิด (ยังไม่ reboot), หรือ module เสีย

---

## 3. กล้อง

**USB webcam** — เสียบแล้วจบ ตรวจด้วย:

```bash
ls /dev/video*            # ควรมี video0
sudo apt install -y v4l-utils && v4l2-ctl --list-devices
```

**Pi Camera (CSI)** — ต้องใช้สาย 22-pin ฝั่ง Pi 5:

```bash
sudo apt install -y python3-picamera2
rpicam-hello -t 2000       # หน้าต่าง preview 2 วิ (ถ้ามีจอ) หรือ rpicam-still -o t.jpg
```

`vision.py` เลือกกล้องด้วย `--camera 0` (USB) หรือ `--camera picam` (Pi Camera)
*หมายเหตุ:* Pi 5 ไม่มีช่องต่อกล้องแบบเก่า ต้องใช้สายที่แถมมากับ Pi 5 เท่านั้น

---

## 4. Mosquitto (MQTT broker)

```bash
sudo apt install -y mosquitto mosquitto-clients
sudo cp ~/iot/gateway/mosquitto/garage.conf /etc/mosquitto/conf.d/
sudo systemctl restart mosquitto
sudo systemctl enable mosquitto

# ทดสอบว่า broker รับ-ส่งได้ (เปิด 2 terminal)
mosquitto_sub -h localhost -t 'test/#' -v
mosquitto_pub -h localhost -t test/hello -m hi
```

`garage.conf` ตั้ง `listener 1883 0.0.0.0` + `allow_anonymous true` เพื่อให้ ESP32
ในวง LAN เดียวกันต่อได้ (ใช้เฉพาะงาน demo ห้ามใช้บนอินเทอร์เน็ต)

---

## 5. Node.js + Express server

Debian Bookworm ให้ Node 18 ซึ่งเก่าไป (`package.json` ต้องการ ≥ 20) จึงลงจาก NodeSource:

```bash
curl -fsSL https://deb.nodesource.com/setup_20.x | sudo -E bash -
sudo apt install -y nodejs build-essential
node -v            # v20.x

cd ~/iot/gateway/server
npm install
cp .env.example .env
nano .env
```

ค่าใน `.env` ที่ต้องแก้บน Pi:

```ini
MQTT_URL=mqtt://localhost:1883
MQTT_EMBEDDED=false        # ใช้ Mosquitto ไม่ใช่ broker ในตัว
DATA_DIR=../data           # ที่เก็บ garage.db + snapshots/ (ไม่ใช้ร่วมกับ vision แล้ว)
VISION_URL=http://127.0.0.1:8000   # server ดึงภาพนิ่งจาก FastAPI
VISION_PORT=8000                   # พอร์ตที่ browser ใช้เล่นสตรีม
VISION_PUBLIC_URL=                 # เว้นว่าง = http://<host ของ dashboard>:8000
INFLUX_URL=http://localhost:8086
INFLUX_TOKEN=<token จากขั้น 6>
GEMINI_API_KEY=<key>       # ไม่ใส่ก็ได้ แค่ไม่ได้ข้อความวิเคราะห์จาก AI
```

รันทดสอบ:

```bash
npm start
curl -s localhost:3000/api/state | head
```

เปิด `http://garage.local:3000` จากมือถือ/โน้ตบุ๊กในวง WiFi เดียวกัน

### InfluxDB 2.x (ถ้าต้องการ history charts ตาม rubric)

```bash
# ติดตั้งตาม https://docs.influxdata.com/influxdb/v2/install/ (Linux arm64)
influx setup --org garage --bucket garage --username admin --password '<pw>' --force
influx auth list          # คัดลอก token → INFLUX_TOKEN ใน .env
```

ข้ามขั้นนี้ได้: server จะเก็บค่าลง SQLite แทน แต่กราฟย้อนหลังจะไม่มี

---

## 6. Python + vision.py

```bash
sudo apt install -y python3-venv python3-pip
cd ~/iot/gateway/vision
python3 -m venv .venv --system-site-packages   # จำเป็น: ให้ picamera2 ที่ลงจาก apt มองเห็น
.venv/bin/pip install -U pip
.venv/bin/pip install -r requirements.txt
```

`--system-site-packages` สำคัญมากถ้าใช้ Pi Camera — ถ้าลืมจะได้
`ModuleNotFoundError: No module named 'picamera2'`

> ตั้งแต่ตัด OCR/ป้ายทะเบียนออก `requirements.txt` ไม่มี `easyocr` แล้ว ประหยัดเวลา
> ติดตั้งและพื้นที่ดิสก์ไปได้เยอะ (เหลือ `ultralytics` + `torch` เป็นตัวใหญ่)
> `plate.py` / `evaluate.py` ยังอยู่ในโฟลเดอร์ แต่ใช้เฉพาะงาน evaluation นอกเวลา
> รันจริง — ถ้าจะใช้ต้อง `pip install easyocr pillow` เพิ่มเอง
>
> `fastapi` + `uvicorn` อยู่ใน `requirements.txt` แล้ว — ตัวสตรีมภาพวิ่งบนสองตัวนี้

**ถ้า `pip` เริ่ม compile opencv นานผิดปกติ** (เป็นชั่วโมง) ให้ Ctrl-C แล้วใช้ทางลัด:

```bash
.venv/bin/pip install opencv-python-headless --extra-index-url https://www.piwheels.org/simple
# หรือ: sudo apt install -y python3-opencv  แล้วใช้ opencv จากระบบ
```

### ทดสอบ (ครั้งแรกต้องมีเน็ตเพื่อโหลด yolo11n.pt ~6 MB)

```bash
# terminal 1: ดูก่อนว่ามีอะไรเข้ามาบ้าง
mosquitto_sub -h localhost -t 'garage/gateway/#' -v

# terminal 2
cd ~/iot/gateway/vision
.venv/bin/python vision.py --camera 0            # USB webcam
# .venv/bin/python vision.py --camera picam      # Pi Camera
# .venv/bin/python vision.py --camera test.mp4 --no-mpu   # ทดสอบด้วยไฟล์
```

ควรเห็น `[vision] streaming on http://0.0.0.0:8000/stream` และใน terminal 1 มี
`garage/gateway/vision {"person":false,"car":true,"fps":6.5}` ทุก ~1 วิ
พร้อม `garage/gateway/door_angle {"angle": 1.8, "gyro": 0.6}` ทุก 1 วิ (และทันทีที่ประตูขยับ)

ตรวจว่า **สตรีมภาพ** ทำงาน (ไม่ต้องเปิด dashboard):

```bash
curl -s localhost:8000/health          # {"person":false,...,"camera":true,...}
curl -sI localhost:8000/stream | head -3   # multipart/x-mixed-replace; boundary=frame
# เปิดในเบราว์เซอร์จากมือถือ/โน้ตบุ๊ก:  http://<pi-ip>:8000/
```

จากนั้นเปิด dashboard → การ์ดกล้องขึ้นภาพสดพร้อมกรอบ `car 0.8x` และตัวเลข fps
(ภาพมาจาก `http://<pi-ip>:8000/stream` โดยตรง ไม่ผ่าน Express)

**ถ้า fps ต่ำ** (ปกติ Pi 5 ได้ ~5–8 fps ที่ imgsz 320):

```bash
.venv/bin/python vision.py --camera 0 --imgsz 320 --conf 0.45
# ลด bandwidth: --stream-width 640 --max-fps 10
```

**ถ้าอยากลอง ONNX** (เร็วกว่า torch บน CPU ประมาณ 1.5–2 เท่า) — export บนโน้ตบุ๊ก
ก่อนแล้วคัดลอกไฟล์มาที่ Pi:

```bash
yolo export model=yolo11n.pt format=onnx imgsz=320 simplify=True   # บนโน้ตบุ๊ก
.venv/bin/pip install onnxruntime
.venv/bin/python vision.py --camera 0 --model yolo11n.onnx
```

`--model none` = ไม่ detect เลย สตรีมอย่างเดียว (ไม่ต้องลง torch — ใช้ทดสอบกล้องได้)

---

## 7. ให้เริ่มเองตอนบูต (systemd)

```bash
sudo cp ~/iot/gateway/systemd/garage-server.service /etc/systemd/system/
sudo cp ~/iot/gateway/systemd/garage-vision.service /etc/systemd/system/
sudo nano /etc/systemd/system/garage-vision.service   # ถ้า user/path ไม่ใช่ pi/~/iot ให้แก้
```

`garage-vision.service` ต้องชี้ไปที่ venv:

```ini
WorkingDirectory=/home/pi/iot/gateway/vision
ExecStart=/home/pi/iot/gateway/vision/.venv/bin/python vision.py --camera 0 --port 8000
Restart=always
User=pi
```

```bash
sudo systemctl daemon-reload
sudo systemctl enable --now garage-server garage-vision
systemctl status garage-vision --no-pager
journalctl -u garage-vision -f          # ดู log สด
```

ใช้ `--camera picam` ใน unit ด้วยถ้าใช้ Pi Camera

> **พอร์ต 8000 ต้องเข้าถึงได้จากมือถือ** — Express (3000) กับ vision (8000) เป็นคนละ port
> ถ้าเปิด ufw ไว้ให้ `sudo ufw allow 8000/tcp` และอย่าลืมว่า dashboard ที่เปิดผ่าน `https://`
> จะเล่นสตรีม `http://` ไม่ได้ (mixed content) — ในวง LAN ให้ใช้ `http://` ทั้งคู่

---

## 8. เช็กลิสต์ก่อนส่งงาน

- [ ] `mosquitto_sub -t '#' -v` เห็นทั้ง `garage/sensor/*` (ESP32) และ `garage/gateway/*` (Pi)
- [ ] `garage/sensor/status` = `online`, `garage/gateway/status` = `online`
- [ ] `curl -s localhost:8000/health` ตอบ `"camera":true`
- [ ] เปิด `http://<pi-ip>:8000/` เห็นภาพสด (ทดสอบว่า port 8000 ทะลุ LAN)
- [ ] dashboard ขึ้นภาพกล้องสด + fps (เล่น `/stream` จาก :8000)
- [ ] เอารถเข้าใกล้ผนัง < `PARKED_CM` ค้าง 3 วิ → มี event "จอดรถ" + รูปใน `data/snapshots/`
- [ ] เปิด ระบบกันขโมย แล้วเดินผ่านกล้อง → แบนเนอร์แดง "ขโมยเข้า"
- [ ] มีคน/รถเข้า (โหมด auto) → ไฟสว่างขึ้น (ถ้าต่อรีเลย์)
- [ ] ปิดประตูจาก dashboard แล้วยกประตูขึ้นเองด้วยมือ > 30° → แบนเนอร์แดง "ประตูถูกเปิดทั้งที่ระบบสั่งปิดไว้" + ผลวิเคราะห์ Gemini
- [ ] เปิด/ปิดประตูจาก dashboard ตามปกติ → **ไม่** ขึ้นแจ้งเตือน
- [ ] `sudo reboot` แล้วทุก service กลับมาเอง

---

## 9. แก้ปัญหาที่เจอบ่อย

| อาการ | สาเหตุ / วิธีแก้ |
|---|---|
| `cannot open camera 0` | USB ไม่พอไฟ / `/dev/video*` ไม่มี / ใส่ `--camera picam` เมื่อใช้ Pi Camera |
| `ModuleNotFoundError: picamera2` | สร้าง venv โดยไม่มี `--system-site-packages` → ลบ `.venv` แล้วสร้างใหม่ |
| `[mpu6050] not found at 0x68 on I2C bus 1` | I2C ยังไม่เปิด, สายสลับ, ลืม reboot หลัง `raspi-config`, หรือ AD0 ต่อ 3V3 (ใช้ `MPU_ADDR=0x69`) |
| มุมประตูไม่เปลี่ยนตอนเปิด/ปิด | แกนผิด: ดูสคริปต์ใน wiring.md Step 9 แล้วตั้ง `MPU_AXIS` ให้ตรงกับแกนที่ชี้ลงตอนประตูปิด |
| ขึ้น "ประตูถูกเปิด" ทั้งที่สั่งจาก dashboard | ประตูขยับช้ากว่า `DOOR_GRACE_S` (เพิ่มค่า) หรือ `DOOR_OPEN_DEG` ต่ำเกินไป |
| `garage/gateway/*` ไม่มีอะไรเลย | broker ไม่รัน หรือ `--mqtt-host` ผิด; `systemctl status mosquitto` |
| dashboard ไม่ขึ้นรูป แต่ MQTT ปกติ | browser ต่อ `http://<dashboard-host>:8000/stream` ไม่ได้ — เช็ค `VISION_PORT`, firewall, และเปิด `http://<pi-ip>:8000/` ดูตรงๆ |
| ภาพขึ้นแต่ค้าง (frozen) | server เหลือ still เก่าไว้เป็น fallback; ถ้า `/health` ขึ้น `"camera":false` ให้ดู log ของ vision (กล้องหลุด/สาย CSI) |
| สตรีมกินเน็ตมาก | ลด `--stream-width 640 --max-fps 10` หรือเพิ่ม `--jpeg-quality 60` |
| `pip install` ค้างที่ torch นานมาก | ปกติ (10–15 นาที) ถ้าเกิน 30 นาที เช็คเน็ต/พื้นที่ `df -h` |
| fps ต่ำกว่า 3 | ลด `--imgsz 320`, ปิดแอปอื่น, ดู `vcgencmd measure_temp` (ต้อง < 80°C, ใส่พัดลม) |
| ภาพกระตุก/หน่วง | Pi 5 ไม่มี hardware encoder — MJPEG ต้อง encode ด้วย CPU ทุกเฟรม; ลด fps/ความละเอียด หรือใช้ ONNX |
| server ขึ้นแต่ ESP32 ไม่ต่อ | ESP32 ต้องชี้ IP ของ Pi ไม่ใช่ `localhost`; เช็คว่าอยู่วง WiFi เดียวกัน |
