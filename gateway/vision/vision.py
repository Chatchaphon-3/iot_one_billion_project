"""Gateway vision service (Raspberry Pi 5).

Camera -> YOLO (person / car) -> annotated JPEG, served over HTTP by FastAPI:

    GET /stream        MJPEG (multipart/x-mixed-replace), the live view for the dashboard
    GET /snapshot.jpg  the latest annotated frame (the Express server saves it on events)
    GET /health        fps + what is detected right now
    GET /              a plain page showing /stream (handy for a quick check on the Pi)

Detection state still goes to MQTT, which stays the control channel:

    garage/gateway/vision  {"person":false,"car":true,"fps":6.5}
    garage/gateway/door_angle  {"angle":3.2,"gyro":1.4}   MPU-6050 on the door leaf
    garage/gateway/lux     {"lux":35.2}   BH1750 light sensor
    garage/gateway/status  online / offline (LWT)

Nothing is written to disk any more: the Express server pulls /snapshot.jpg when it
needs a photo for an event, and the dashboard plays /stream directly.

Run:  python vision.py --camera 0            (USB webcam)
      python vision.py --camera picam        (Pi Camera via picamera2)
      python vision.py --camera video.mp4    (recorded clip, for testing)
      python vision.py --camera 0 --model none   (no YOLO: stream only, no torch needed)
      python vision.py --camera 0 --no-mpu --no-bh1750   (laptop: no I2C sensors)

Model: `--model` takes any Ultralytics weights or export (yolo11n.pt, yolov8n.pt,
yolo11n.onnx, ...). `--model none` skips detection entirely.
"""
import argparse
import json
import math
import os
import sys
import threading
import time

import cv2
import paho.mqtt.client as mqtt
import uvicorn
from fastapi import FastAPI, Response
from fastapi.responses import HTMLResponse, StreamingResponse

PERSON, VEHICLES = 0, {2, 3, 5, 7}  # COCO: person; car, motorcycle, bus, truck
BOUNDARY = "frame"
NO_FRAME_TIMEOUT = 5.0  # no new frame for this long => the camera is stuck


def parse_args():
    p = argparse.ArgumentParser()
    p.add_argument("--host", default=os.getenv("VISION_HOST", "0.0.0.0"),
                   help="listen address for the stream (0.0.0.0 so the phone can reach it)")
    p.add_argument("--port", type=int, default=int(os.getenv("VISION_PORT", "8000")))
    p.add_argument("--mqtt-host", default=os.getenv("MQTT_HOST", "localhost"))
    p.add_argument("--mqtt-port", type=int, default=int(os.getenv("MQTT_PORT", "1883")))
    p.add_argument("--camera", default=os.getenv("CAMERA", "0"))
    p.add_argument("--model", default=os.getenv("YOLO_MODEL", "yolo11n.pt"),
                   help="Ultralytics weights/export, or 'none' to skip detection")
    p.add_argument("--imgsz", type=int, default=int(os.getenv("IMGSZ", "320")))
    p.add_argument("--conf", type=float, default=float(os.getenv("CONF", "0.4")))
    p.add_argument("--stream-width", type=int, default=int(os.getenv("STREAM_WIDTH", "960")),
                   help="downscale the stream to this width (0 = keep the camera size)")
    p.add_argument("--jpeg-quality", type=int, default=int(os.getenv("JPEG_QUALITY", "72")))
    p.add_argument("--max-fps", type=float, default=float(os.getenv("VISION_MAX_FPS", "15")),
                   help="cap the frame rate (bandwidth/CPU); detection is usually slower already")
    p.add_argument("--no-mpu", action="store_true", help="skip the I2C MPU-6050 on the door")
    p.add_argument("--mpu-addr", type=lambda v: int(v, 0), default=int(os.getenv("MPU_ADDR", "0x68"), 0),
                   help="0x68 (AD0 to GND, default) or 0x69 (AD0 to 3V3)")
    p.add_argument("--mpu-axis", choices="xyz", default=os.getenv("MPU_AXIS", "y"),
                   help="the board axis that points straight down when the door is closed")
    p.add_argument("--no-bh1750", action="store_true", help="skip the I2C BH1750 light sensor")
    p.add_argument("--bh1750-bus", type=int, default=int(os.getenv("BH1750_BUS", "3")),
                   help="I2C bus: 3 = software bus on GPIO17/18 (default), 1 = shared with the MPU-6050")
    p.add_argument("--bh1750-addr", type=lambda v: int(v, 0), default=int(os.getenv("BH1750_ADDR", "0x23"), 0),
                   help="0x23 (ADDR empty or GND, default) or 0x5c (ADDR to 3V3)")
    return p.parse_args()


# ---------- camera ----------

class Camera:
    def __init__(self, source):
        self.picam = None
        if source == "picam":
            from picamera2 import Picamera2

            self.picam = Picamera2()
            # "RGB888" in picamera2 is BGR byte order, which is what OpenCV expects.
            self.picam.configure(self.picam.create_video_configuration(main={"size": (1280, 720), "format": "RGB888"}))
            self.picam.start()
        else:
            self.cap = cv2.VideoCapture(int(source) if source.isdigit() else source)
            self.cap.set(cv2.CAP_PROP_FRAME_WIDTH, 1280)
            self.cap.set(cv2.CAP_PROP_FRAME_HEIGHT, 720)
            if not self.cap.isOpened():
                raise SystemExit(f"cannot open camera {source!r}")
            self.is_file = not source.isdigit()

    def read(self):
        if self.picam:
            return self.picam.capture_array()
        ok, frame = self.cap.read()
        if not ok and getattr(self, "is_file", False):  # loop test videos
            self.cap.set(cv2.CAP_PROP_POS_FRAMES, 0)
            ok, frame = self.cap.read()
        return frame if ok else None


# ---------- detection ----------

class Detector:
    """Thin YOLO wrapper. `--model none` keeps the stream working without torch."""

    def __init__(self, model, imgsz, conf):
        self.imgsz, self.conf, self.model = imgsz, conf, None
        if model and model.lower() != "none":
            from ultralytics import YOLO

            self.model = YOLO(model)

    def detect(self, frame):
        """Returns (persons, cars, seconds). Each box is ((x1,y1,x2,y2), conf)."""
        if self.model is None:
            return [], [], 0.0
        t0 = time.time()
        det = self.model.predict(frame, imgsz=self.imgsz, conf=self.conf,
                                 classes=[PERSON, *VEHICLES], verbose=False)[0]
        elapsed = time.time() - t0
        persons, cars = [], []
        for b in det.boxes:
            cls, xyxy = int(b.cls), b.xyxy[0].tolist()
            (persons if cls == PERSON else cars).append((xyxy, float(b.conf)))
        return persons, cars, elapsed


def annotate(frame, persons, cars, fps, width, quality):
    """Draw the boxes and the fps counter, then encode one JPEG."""
    vis = frame.copy()
    for boxes, color, label in ((cars, (60, 200, 60), "car"), (persons, (40, 40, 230), "person")):
        for (x1, y1, x2, y2), conf in boxes:
            cv2.rectangle(vis, (int(x1), int(y1)), (int(x2), int(y2)), color, 2)
            cv2.putText(vis, f"{label} {conf:.2f}", (int(x1), int(y1) - 6),
                        cv2.FONT_HERSHEY_SIMPLEX, 0.6, color, 2)
    cv2.putText(vis, f"{fps:.1f} fps", (10, vis.shape[0] - 12),
                cv2.FONT_HERSHEY_SIMPLEX, 0.6, (255, 255, 255), 2)
    if width and vis.shape[1] > width:  # smaller frames = much less WiFi traffic
        height = round(vis.shape[0] * width / vis.shape[1])
        vis = cv2.resize(vis, (width, height), interpolation=cv2.INTER_AREA)
    ok, buf = cv2.imencode(".jpg", vis, [cv2.IMWRITE_JPEG_QUALITY, quality])
    return buf.tobytes() if ok else None


# ---------- MPU-6050 on the door (I2C, 0x68, SDA=GPIO2 pin 3, SCL=GPIO3 pin 5) ----------
#
# The board is stuck on the door leaf. Only the accelerometer is needed for the angle:
# with the door closed, `axis` lines up with gravity (0 deg); as a tilt-up door swings
# open it turns towards horizontal (~90 deg). The gyro rate is sent too, as "the door
# is moving right now". The server decides open/closed and compares it with the servo.

MPU_PWR_MGMT_1, MPU_CONFIG, MPU_ACCEL_XOUT_H = 0x6B, 0x1A, 0x3B
ACCEL_LSB_PER_G, GYRO_LSB_PER_DPS = 16384.0, 131.0  # power-on ranges: +-2 g, +-250 deg/s


def _s16(hi, lo):
    v = (hi << 8) | lo
    return v - 65536 if v & 0x8000 else v


def mpu6050_loop(client, stop, addr, axis):
    try:
        from smbus2 import SMBus
    except ImportError:
        print("[mpu6050] smbus2 not installed, door sensor disabled")
        return
    try:
        bus = SMBus(1)
        bus.write_byte_data(addr, MPU_PWR_MGMT_1, 0x00)  # wake up (it boots asleep)
        bus.write_byte_data(addr, MPU_CONFIG, 0x03)      # 44 Hz low-pass: ignore small knocks
    except OSError as e:
        print(f"[mpu6050] not found at {addr:#04x} on I2C bus 1: {e}")
        return
    print(f"[mpu6050] ready at {addr:#04x}, door axis={axis}")
    idx = "xyz".index(axis)
    angle, gyro_peak, last_sent, last_pub = None, 0.0, None, 0.0
    while not stop.is_set():
        try:
            r = bus.read_i2c_block_data(addr, MPU_ACCEL_XOUT_H, 14)
            acc = [_s16(r[i], r[i + 1]) / ACCEL_LSB_PER_G for i in (0, 2, 4)]
            gyr = [_s16(r[i], r[i + 1]) / GYRO_LSB_PER_DPS for i in (8, 10, 12)]
            g = math.sqrt(sum(a * a for a in acc)) or 1.0
            # abs(): mounting the board upside down gives the same angle
            raw = math.degrees(math.acos(min(1.0, abs(acc[idx]) / g)))
            angle = raw if angle is None else 0.7 * angle + 0.3 * raw  # smooth out vibration
            gyro_peak = max(gyro_peak, math.sqrt(sum(w * w for w in gyr)))
            now = time.time()
            if last_sent is None or abs(angle - last_sent) >= 1 or now - last_pub >= 1:
                client.publish("garage/gateway/door_angle",
                               json.dumps({"angle": round(angle, 1), "gyro": round(gyro_peak, 1)}))
                last_sent, last_pub, gyro_peak = angle, now, 0.0
        except OSError as e:
            print(f"[mpu6050] read error: {e}")
            stop.wait(1)
        stop.wait(0.1)


# ---------- BH1750 light sensor (I2C, 0x23, SDA=GPIO18 pin 12, SCL=GPIO17 pin 11) ----------
#
# GPIO17/18 have no hardware I2C, so this is a software bus made by /boot/firmware/config.txt:
#   dtoverlay=i2c-gpio,bus=3,i2c_gpio_sda=18,i2c_gpio_scl=17

BH1750_POWER_ON, BH1750_CONT_HIRES = 0x01, 0x10  # continuous, 1 lx steps, up to 180 ms per reading


def bh1750_loop(client, stop, bus_no, addr):
    try:
        from smbus2 import SMBus, i2c_msg
    except ImportError:
        print("[bh1750] smbus2 not installed, light sensor disabled")
        return
    last_error = None
    while not stop.is_set():
        try:
            with SMBus(bus_no) as bus:
                bus.write_byte(addr, BH1750_POWER_ON)
                bus.write_byte(addr, BH1750_CONT_HIRES)
                stop.wait(0.2)  # the first reading is not ready before this
                print(f"[bh1750] ready at {addr:#04x} on I2C bus {bus_no}")
                last_error = None
                while not stop.is_set():
                    msg = i2c_msg.read(addr, 2)
                    bus.i2c_rdwr(msg)
                    hi, lo = list(msg)
                    client.publish("garage/gateway/lux", json.dumps({"lux": round(((hi << 8) | lo) / 1.2, 1)}))
                    stop.wait(2)
        except OSError as e:  # bus missing or a loose wire: set the sensor up again
            if str(e) != last_error:
                last_error = str(e)
                print(f"[bh1750] no answer at {addr:#04x} on I2C bus {bus_no}, retrying: {e}")
            stop.wait(5)


# ---------- service ----------

class VisionService:
    def __init__(self, args):
        self.args = args
        self.cam = Camera(args.camera)
        self.detector = Detector(args.model, args.imgsz, args.conf)
        self.stop = threading.Event()
        self.cond = threading.Condition()
        self.state = {"person": False, "car": False, "fps": 0.0}
        self._jpeg = None
        self._seq = 0
        self._frame_ts = 0.0

        self.client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id="garage-vision")
        self.client.will_set("garage/gateway/status", "offline", retain=True)
        self.client.on_connect = lambda c, *_: c.publish("garage/gateway/status", "online", retain=True)
        self.client.connect_async(args.mqtt_host, args.mqtt_port)
        self.client.loop_start()

    # -- lifecycle

    def start(self):
        if not self.args.no_mpu:
            threading.Thread(target=mpu6050_loop, daemon=True,
                             args=(self.client, self.stop, self.args.mpu_addr, self.args.mpu_axis)).start()
        if not self.args.no_bh1750:
            threading.Thread(target=bh1750_loop, daemon=True,
                             args=(self.client, self.stop, self.args.bh1750_bus, self.args.bh1750_addr)).start()
        threading.Thread(target=self._loop, daemon=True).start()

    def shutdown(self):
        self.stop.set()
        with self.cond:
            self.cond.notify_all()
        self.client.publish("garage/gateway/status", "offline", retain=True)
        self.client.loop_stop()

    def _loop(self):
        fps, last_pub = 0.0, 0.0
        prev = None
        min_interval = 1.0 / self.args.max_fps if self.args.max_fps > 0 else 0.0
        while not self.stop.is_set():
            started = time.time()
            frame = self.cam.read()
            if frame is None:
                time.sleep(0.1)
                continue

            persons, cars, elapsed = self.detector.detect(frame)
            if elapsed > 0:
                fps = 1 / elapsed if fps == 0 else 0.9 * fps + 0.1 / max(elapsed, 1e-6)

            jpeg = annotate(frame, persons, cars, fps, self.args.stream_width, self.args.jpeg_quality)
            now = time.time()
            if jpeg:
                with self.cond:
                    self._jpeg, self._seq, self._frame_ts = jpeg, self._seq + 1, now
                    self.cond.notify_all()

            self.state = {"person": bool(persons), "car": bool(cars), "fps": round(fps, 1)}
            key = {"person": self.state["person"], "car": self.state["car"]}
            if key != prev or now - last_pub > 1:  # change, and a heartbeat every second
                self.client.publish("garage/gateway/vision", json.dumps(self.state, ensure_ascii=False))
                prev, last_pub = key, now

            # A file source (or a fast camera) would otherwise spin the loop, so cap it.
            if min_interval:
                self.stop.wait(max(0.0, min_interval - (time.time() - started)))

    # -- frame access

    def frame(self):
        with self.cond:
            return self._jpeg

    def alive(self):
        return self._jpeg is not None and time.time() - self._frame_ts < NO_FRAME_TIMEOUT

    def mjpeg(self):
        """Yields multipart chunks; one caller (browser) per generator."""
        last = -1
        while not self.stop.is_set():
            with self.cond:
                if self._seq == last:
                    self.cond.wait(1.0)
                if self._seq == last:  # nothing new in the last second
                    if not self.alive():
                        return  # camera stuck: end the response, the browser retries
                    continue
                last, jpeg = self._seq, self._jpeg
            if not jpeg:
                return
            yield (b"--" + BOUNDARY.encode() + b"\r\nContent-Type: image/jpeg\r\nContent-Length: "
                   + str(len(jpeg)).encode() + b"\r\n\r\n" + jpeg + b"\r\n")


service: VisionService | None = None
started_at = 0.0

app = FastAPI(title="garage-vision", docs_url=None, redoc_url=None)


@app.get("/stream")
def stream():
    if service is None or service.frame() is None:
        return Response("camera not ready", status_code=503)
    return StreamingResponse(
        service.mjpeg(),
        media_type=f"multipart/x-mixed-replace; boundary={BOUNDARY}",
        headers={"Cache-Control": "no-store"},
    )


@app.get("/snapshot.jpg")
def snapshot():
    jpeg = service.frame() if service else None
    if not jpeg:
        return Response("camera not ready", status_code=503)
    return Response(jpeg, media_type="image/jpeg", headers={"Cache-Control": "no-store"})


@app.get("/health")
def health():
    state = dict(service.state) if service else {}
    state["camera"] = bool(service and service.alive())
    state["uptime_s"] = round(time.time() - started_at, 1) if started_at else 0
    return state


@app.get("/", response_class=HTMLResponse)
def index():
    # A five-line page: open http://<pi>:8000 to check the camera without the dashboard.
    return ('<!doctype html><meta charset="utf-8"><title>garage vision</title>'
            '<body style="margin:0;background:#111;color:#999;font:14px system-ui">'
            '<img src="/stream" style="width:100%;display:block">'
            '<p style="padding:8px">/stream · /snapshot.jpg · /health</p>')


def main():
    global service, started_at
    sys.stdout.reconfigure(line_buffering=True)  # so journalctl shows the prints at once
    args = parse_args()
    print(f"[vision] camera={args.camera} model={args.model} imgsz={args.imgsz}")
    service = VisionService(args)
    service.start()
    started_at = time.time()
    print(f"[vision] streaming on http://{args.host}:{args.port}/stream")
    try:
        uvicorn.run(app, host=args.host, port=args.port, log_level="warning")
    finally:
        service.shutdown()


if __name__ == "__main__":
    main()
