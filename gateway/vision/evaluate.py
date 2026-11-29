"""Offline evaluation for the report (rubric 9.1 quantitative + 9.2 qualitative).

Dataset layout:
    dataset/
      labels.csv        filename,plate        (plate empty = no car / no readable plate)
      img001.jpg ...

Run:
    python evaluate.py dataset/ --out eval_out/

Outputs:
    eval_out/results.csv    per-image prediction, timings, correctness
    eval_out/summary.json   FPS (detection, OCR, end-to-end), car detection rate,
                            plate exact-match accuracy, character accuracy (1 - CER)
    eval_out/success/*.jpg  annotated examples that worked
    eval_out/failure/*.jpg  annotated examples that failed (with the reason)
"""
import argparse
import csv
import json
import statistics
import time
from pathlib import Path

import cv2
import numpy as np
from ultralytics import YOLO

from plate import PlateReader, normalize

VEHICLES = [2, 3, 5, 7]
THAI_FONTS = [
    "/usr/share/fonts/truetype/tlwg/Garuda.ttf",
    "/usr/share/fonts/truetype/noto/NotoSansThai-Regular.ttf",
    "C:/Windows/Fonts/tahoma.ttf",
    "C:/Windows/Fonts/LeelawUI.ttf",
]


def levenshtein(a, b):
    prev = list(range(len(b) + 1))
    for i, ca in enumerate(a, 1):
        cur = [i]
        for j, cb in enumerate(b, 1):
            cur.append(min(prev[j] + 1, cur[j - 1] + 1, prev[j - 1] + (ca != cb)))
        prev = cur
    return prev[-1]


def put_text(img, lines, color):
    """Draw (possibly Thai) text: OpenCV's fonts have no Thai glyphs, so use PIL when possible."""
    try:
        from PIL import Image, ImageDraw, ImageFont

        font_path = next((f for f in THAI_FONTS if Path(f).exists()), None)
        font = ImageFont.truetype(font_path, 22) if font_path else ImageFont.load_default()
        pil = Image.fromarray(cv2.cvtColor(img, cv2.COLOR_BGR2RGB))
        draw = ImageDraw.Draw(pil)
        for i, line in enumerate(lines):
            draw.rectangle([0, i * 30, img.shape[1], i * 30 + 30], fill=(0, 0, 0))
            draw.text((8, i * 30 + 3), line, font=font, fill=color[::-1])
        return cv2.cvtColor(np.array(pil), cv2.COLOR_RGB2BGR)
    except ImportError:
        for i, line in enumerate(lines):
            cv2.putText(img, line.encode("ascii", "replace").decode(), (8, 24 + i * 30),
                        cv2.FONT_HERSHEY_SIMPLEX, 0.7, color, 2)
        return img


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("dataset", type=Path)
    ap.add_argument("--out", type=Path, default=Path("eval_out"))
    ap.add_argument("--model", default="yolo11n.pt")
    ap.add_argument("--plate-model", default=None)
    ap.add_argument("--imgsz", type=int, default=416)
    ap.add_argument("--conf", type=float, default=0.4)
    args = ap.parse_args()

    for d in ("success", "failure"):
        (args.out / d).mkdir(parents=True, exist_ok=True)

    with open(args.dataset / "labels.csv", encoding="utf-8-sig") as f:
        labels = list(csv.DictReader(f))

    model = YOLO(args.model)
    reader = PlateReader(plate_model=args.plate_model)
    model.predict(np.zeros((args.imgsz, args.imgsz, 3), np.uint8), imgsz=args.imgsz, verbose=False)  # warm-up

    rows, det_times, ocr_times, total_times = [], [], [], []
    for item in labels:
        img = cv2.imread(str(args.dataset / item["filename"]))
        if img is None:
            print(f"skip unreadable {item['filename']}")
            continue
        truth = normalize(item.get("plate") or "")

        t0 = time.perf_counter()
        det = model.predict(img, imgsz=args.imgsz, conf=args.conf, classes=VEHICLES, verbose=False)[0]
        t1 = time.perf_counter()
        boxes = det.boxes.xyxy.tolist()
        car_box = max(boxes, key=lambda b: (b[2] - b[0]) * (b[3] - b[1])) if boxes else None
        # Same as the live system: OCR only runs when a car was detected.
        res = reader.read(img, car_box) if car_box else None
        t2 = time.perf_counter()

        det_times.append(t1 - t0)
        if car_box:
            ocr_times.append(t2 - t1)
        total_times.append(t2 - t0)

        pred = normalize(res["plate"]) if res else ""
        exact = pred == truth
        char_acc = 1 - levenshtein(pred, truth) / max(len(truth), 1) if truth else float(not pred)
        if exact:
            reason = "ok"
        elif truth and not car_box:
            reason = "car not detected"
        elif truth and not res:
            reason = "no plate text found"
        elif not truth and pred:
            reason = "false plate"
        else:
            reason = "wrong characters"

        rows.append({
            "filename": item["filename"], "truth": item.get("plate") or "", "pred": res["plate"] if res else "",
            "ocr_conf": res["conf"] if res else "", "car_detected": bool(car_box), "exact": exact,
            "char_acc": round(max(char_acc, 0), 3), "reason": reason,
            "det_ms": round((t1 - t0) * 1000, 1), "total_ms": round((t2 - t0) * 1000, 1),
        })

        vis = img.copy()
        if car_box:
            x1, y1, x2, y2 = (int(v) for v in car_box)
            cv2.rectangle(vis, (x1, y1), (x2, y2), (60, 200, 60), 3)
        if res and res.get("box"):
            x1, y1, x2, y2 = res["box"]
            cv2.rectangle(vis, (x1, y1), (x2, y2), (0, 200, 255), 2)
        color = (60, 200, 60) if exact else (60, 60, 230)
        vis = put_text(vis, [f"truth: {item.get('plate') or '-'}", f"pred:  {res['plate'] if res else '-'}  ({reason})"], color)
        cv2.imwrite(str(args.out / ("success" if exact else "failure") / item["filename"]), vis)
        print(f"{item['filename']:<24} truth={item.get('plate') or '-':<12} pred={rows[-1]['pred'] or '-':<12} {reason}")

    with open(args.out / "results.csv", "w", newline="", encoding="utf-8-sig") as f:
        w = csv.DictWriter(f, fieldnames=list(rows[0].keys()))
        w.writeheader()
        w.writerows(rows)

    with_plate = [r for r in rows if r["truth"]]
    mean = lambda xs: statistics.mean(xs) if xs else 0
    summary = {
        "images": len(rows),
        "images_with_plate": len(with_plate),
        "detection_fps": round(1 / mean(det_times), 2) if det_times else None,
        "ocr_seconds_per_car": round(mean(ocr_times), 3) if ocr_times else None,
        "end_to_end_fps": round(1 / mean(total_times), 2) if total_times else None,
        "car_detection_rate": round(mean([r["car_detected"] for r in with_plate]), 3) if with_plate else None,
        "plate_exact_accuracy": round(mean([r["exact"] for r in with_plate]), 3) if with_plate else None,
        "plate_char_accuracy": round(mean([r["char_acc"] for r in with_plate]), 3) if with_plate else None,
        "overall_accuracy": round(mean([r["exact"] for r in rows]), 3),
        "failure_reasons": {k: sum(r["reason"] == k for r in rows) for k in sorted({r["reason"] for r in rows})},
    }
    (args.out / "summary.json").write_text(json.dumps(summary, indent=2, ensure_ascii=False), encoding="utf-8")
    print(json.dumps(summary, indent=2, ensure_ascii=False))


if __name__ == "__main__":
    main()
