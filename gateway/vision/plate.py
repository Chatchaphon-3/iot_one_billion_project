"""Licence plate reading shared by vision.py (live) and evaluate.py (offline evaluation).

Pipeline: car box (from YOLO) -> optional plate detector -> EasyOCR -> pick the best text.
Without a dedicated plate model, OCR runs on the lower part of the car crop and
candidates are scored by OCR confidence plus how much they look like a Thai plate.
"""
import re

import cv2
import easyocr

# Thai plate: optional leading digit, 1-2 Thai consonants, 1-4 digits, e.g. "กข 2342", "1กข 234"
THAI_PLATE = re.compile(r"^(\d?[ก-ฮ]{1,2})(\d{1,4})$")
# Fallback for toy/foreign plates: 4-8 letters/digits with at least one digit
GENERIC_PLATE = re.compile(r"^(?=.*\d)[A-Z0-9ก-ฮ]{4,8}$")
PROVINCE = re.compile(r"^[ก-๙]{4,}$")


def normalize(text):
    """Uppercase and drop spaces/punctuation so "กข-2342" and "กข 2342" compare equal."""
    return re.sub(r"[^0-9A-Za-zก-๙]", "", text).upper()


def pretty(plate):
    m = THAI_PLATE.match(plate)
    return f"{m.group(1)} {m.group(2)}" if m else plate


class PlateReader:
    def __init__(self, langs=("th", "en"), plate_model=None, gpu=False):
        self.ocr = easyocr.Reader(list(langs), gpu=gpu, verbose=False)
        self.plate_model = None
        if plate_model:
            from ultralytics import YOLO

            self.plate_model = YOLO(plate_model)

    def _plate_region(self, img, car_box):
        h, w = img.shape[:2]
        if car_box is None:
            x1, y1, x2, y2 = 0, 0, w, h
        else:
            x1, y1, x2, y2 = (int(v) for v in car_box)
            # pad a little: plates sit on the bumper edge
            px, py = int((x2 - x1) * 0.05), int((y2 - y1) * 0.05)
            x1, y1, x2, y2 = max(0, x1 - px), max(0, y1 - py), min(w, x2 + px), min(h, y2 + py)
        crop = img[y1:y2, x1:x2]
        if crop.size == 0:
            return None, None

        if self.plate_model is not None:
            res = self.plate_model.predict(crop, conf=0.3, verbose=False)[0]
            if len(res.boxes):
                best = res.boxes[int(res.boxes.conf.argmax())]
                bx1, by1, bx2, by2 = (int(v) for v in best.xyxy[0].tolist())
                return crop[by1:by2, bx1:bx2], (x1 + bx1, y1 + by1, x1 + bx2, y1 + by2)
            return None, None

        # No plate detector: the plate is in the lower ~60% of the car.
        if car_box is not None:
            top = int(crop.shape[0] * 0.4)
            return crop[top:], (x1, y1 + top, x2, y2)
        return crop, (x1, y1, x2, y2)

    def read(self, img, car_box=None):
        """Returns dict(plate, province, conf, box) or None."""
        region, box = self._plate_region(img, car_box)
        if region is None or region.size == 0:
            return None
        # EasyOCR struggles with tiny text: upscale small crops.
        if region.shape[0] < 120:
            scale = 120 / region.shape[0]
            region = cv2.resize(region, None, fx=scale, fy=scale, interpolation=cv2.INTER_CUBIC)

        results = self.ocr.readtext(region)
        # OCR often splits "กข" and "2342" into two boxes: also try joining neighbours on the same line.
        items = sorted(results, key=lambda r: (r[0][0][1], r[0][0][0]))
        candidates = [(normalize(t), c) for _, t, c in items]
        for (_, t1, c1), (_, t2, c2) in zip(items, items[1:]):
            candidates.append((normalize(t1 + t2), (c1 + c2) / 2))

        best, province = None, None
        for text, conf in candidates:
            if PROVINCE.match(text) and not any(ch.isdigit() for ch in text):
                province = text
                continue
            score = conf + (0.3 if THAI_PLATE.match(text) else 0.1 if GENERIC_PLATE.match(text) else -1)
            if score > 0 and (best is None or score > best[1]):
                best = (text, score, conf)
        if best is None:
            return None
        return {"plate": pretty(best[0]), "province": province, "conf": round(float(best[2]), 3), "box": box}
