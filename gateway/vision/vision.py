"""Gateway vision service (Raspberry Pi 5).

- Camera -> YOLO (person / car) -> EasyOCR licence plate
- BH1750 light sensor over I2C
- Publishes to MQTT:  garage/gateway/vision, garage/gateway/lux, garage/gateway/status
- Writes DATA_DIR/latest.jpg for the dashboard (the server copies it into snapshots on events)

Run:  python vision.py --camera 0            (USB webcam)
      python vision.py --camera picam        (Pi Camera via picamera2)
      python vision.py --camera video.mp4    (recorded clip, for testing)
"""
import argparse
import json
import os
import queue
import threading
import time
from pathlib import Path

import cv2
import paho.mqtt.client as mqtt
from ultralytics import YOLO

from plate import PlateReader

HERE = Path(__file__).resolve().parent
PERSON, VEHICLES = 0, {2, 3, 5, 7}  # COCO: person; car, motorcycle, bus, truck


def parse_args():
    p = argparse.ArgumentParser()
    p.add_argument("--mqtt-host", default=os.getenv("MQTT_HOST", "localhost"))
    p.add_argument("--mqtt-port", type=int, default=int(os.getenv("MQTT_PORT", "1883")))
    p.add_argument("--camera", default=os.getenv("CAMERA", "0"))
    p.add_argument("--model", default=os.getenv("YOLO_MODEL", "yolo11n.pt"))
    p.add_argument("--plate-model", default=os.getenv("PLATE_MODEL") or None,
                   help="optional YOLO licence-plate detector weights")
    p.add_argument("--imgsz", type=int, default=int(os.getenv("IMGSZ", "416")))
    p.add_argument("--conf", type=float, default=float(os.getenv("CONF", "0.4")))
    p.add_argument("--ocr-interval", type=float, default=float(os.getenv("OCR_INTERVAL", "2.0")))
    p.add_argument("--data-dir", default=os.getenv("DATA_DIR", str(HERE.parent / "data")))
    p.add_argument("--no-bh1750", action="store_true", help="skip the I2C light sensor")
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


# ---------- BH1750 (I2C, address 0x23, SDA=GPIO2 pin 3, SCL=GPIO3 pin 5) ----------

def bh1750_loop(client, stop):
    try:
        from smbus2 import SMBus, i2c_msg
    except ImportError:
        print("[bh1750] smbus2 not installed, light sensor disabled")
        return
    addr = 0x23
    try:
        bus = SMBus(1)
        bus.write_byte(addr, 0x01)  # power on
        bus.write_byte(addr, 0x10)  # continuous high-resolution mode (1 lx, 120 ms)
    except OSError as e:
        print(f"[bh1750] not found on I2C bus 1: {e}")
        return
    print("[bh1750] ready")
    while not stop.is_set():
        try:
            msg = i2c_msg.read(addr, 2)
            bus.i2c_rdwr(msg)
            hi, lo = list(msg)
            lux = round(((hi << 8) | lo) / 1.2, 1)
            client.publish("garage/gateway/lux", json.dumps({"lux": lux}))
        except OSError as e:
            print(f"[bh1750] read error: {e}")
        stop.wait(2)


# ---------- OCR worker (EasyOCR is slow on a Pi, keep it off the detection loop) ----------

class OcrWorker(threading.Thread):
    def __init__(self, reader):
        super().__init__(daemon=True)
        self.reader = reader
        self.jobs = queue.Queue(maxsize=1)
        self.result = None  # (dict, timestamp)

    def submit(self, frame, box):
        try:
            self.jobs.put_nowait((frame.copy(), box))
            return True
        except queue.Full:
            return False

    def run(self):
        while True:
            frame, box = self.jobs.get()
            t0 = time.time()
            res = self.reader.read(frame, box)
            if res:
                self.result = (res, time.time())
                print(f"[ocr] {res['plate']} ({res['conf']:.2f}) {time.time() - t0:.2f}s")


def main():
    args = parse_args()
    data_dir = Path(args.data_dir)
    data_dir.mkdir(parents=True, exist_ok=True)
    latest = data_dir / "latest.jpg"

    client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id="garage-vision")
    client.will_set("garage/gateway/status", "offline", retain=True)
    client.on_connect = lambda c, *_: c.publish("garage/gateway/status", "online", retain=True)
    client.connect_async(args.mqtt_host, args.mqtt_port)
    client.loop_start()

    stop = threading.Event()
    if not args.no_bh1750:
        threading.Thread(target=bh1750_loop, args=(client, stop), daemon=True).start()

    print("[vision] loading models...")
    model = YOLO(args.model)
    ocr = OcrWorker(PlateReader(plate_model=args.plate_model))
    ocr.start()
    cam = Camera(args.camera)
    print("[vision] running")

    fps = 0.0
    last_ocr = last_jpg = last_pub = 0.0
    prev = None
    try:
        while True:
            frame = cam.read()
            if frame is None:
                time.sleep(0.1)
                continue
            t0 = time.time()
            det = model.predict(frame, imgsz=args.imgsz, conf=args.conf,
                                classes=[PERSON, *VEHICLES], verbose=False)[0]
            dt = time.time() - t0
            fps = 1 / dt if fps == 0 else 0.9 * fps + 0.1 / max(dt, 1e-6)

            persons, cars = [], []
            for b in det.boxes:
                cls, xyxy = int(b.cls), b.xyxy[0].tolist()
                (persons if cls == PERSON else cars).append((xyxy, float(b.conf)))

            now = time.time()
            if cars and now - last_ocr > args.ocr_interval:
                biggest = max(cars, key=lambda c: (c[0][2] - c[0][0]) * (c[0][3] - c[0][1]))
                if ocr.submit(frame, biggest[0]):
                    last_ocr = now

            plate = None
            if ocr.result and now - ocr.result[1] < 5:
                plate = ocr.result[0]

            # annotated frame for the dashboard, ~2 per second
            if now - last_jpg > 0.5:
                vis = frame.copy()
                for (x1, y1, x2, y2), c in cars:
                    cv2.rectangle(vis, (int(x1), int(y1)), (int(x2), int(y2)), (60, 200, 60), 2)
                    cv2.putText(vis, f"car {c:.2f}", (int(x1), int(y1) - 6), cv2.FONT_HERSHEY_SIMPLEX, 0.6, (60, 200, 60), 2)
                for (x1, y1, x2, y2), c in persons:
                    cv2.rectangle(vis, (int(x1), int(y1)), (int(x2), int(y2)), (40, 40, 230), 2)
                    cv2.putText(vis, f"person {c:.2f}", (int(x1), int(y1) - 6), cv2.FONT_HERSHEY_SIMPLEX, 0.6, (40, 40, 230), 2)
                if plate and plate.get("box"):
                    x1, y1, x2, y2 = plate["box"]
                    cv2.rectangle(vis, (x1, y1), (x2, y2), (0, 200, 255), 2)
                cv2.putText(vis, f"{fps:.1f} fps", (10, vis.shape[0] - 12), cv2.FONT_HERSHEY_SIMPLEX, 0.6, (255, 255, 255), 2)
                tmp = data_dir / "latest.tmp.jpg"
                cv2.imwrite(str(tmp), vis, [cv2.IMWRITE_JPEG_QUALITY, 80])
                try:
                    os.replace(tmp, latest)
                except PermissionError:  # Windows: file is being served right now
                    pass
                last_jpg = now

            state = {"person": bool(persons), "car": bool(cars),
                     "plate": plate["plate"] if plate else None,
                     "province": plate["province"] if plate else None,
                     "conf": plate["conf"] if plate else None}
            if state != prev or now - last_pub > 1:
                client.publish("garage/gateway/vision", json.dumps({**state, "fps": round(fps, 1)}, ensure_ascii=False))
                prev, last_pub = state, now
    except KeyboardInterrupt:
        pass
    finally:
        stop.set()
        client.publish("garage/gateway/status", "offline", retain=True)
        client.loop_stop()


if __name__ == "__main__":
    main()
