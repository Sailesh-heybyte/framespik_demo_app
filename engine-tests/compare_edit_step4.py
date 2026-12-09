"""Step 4: apply_grade on one JPEG. Reports ±1 pixel counts. Host compare is NOT RUN here."""
from __future__ import annotations

import argparse
import json
import subprocess
import sys
import tempfile
from pathlib import Path

import numpy as np


def read_px(path: Path) -> np.ndarray:
    text = path.read_bytes().split(b"\n", 1)
    w, h, c = (int(part) for part in text[0].split())
    raw = np.frombuffer(text[1], dtype=np.uint8, count=w * h * c)
    return raw.reshape(h, w, c)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--desktop", type=Path, required=True)
    parser.add_argument("--probe", required=True)
    parser.add_argument("--presets", type=Path, default=Path(r"C:\fpk\testshots"))
    parser.add_argument("--photos", type=Path, required=True)
    parser.add_argument("--data", type=Path, default=Path(r"C:\fpk\edit-data.bin"))
    args = parser.parse_args()
    if not Path(args.probe).is_file() or not args.data.is_file():
        print("TOTAL differences: NOT RUN")
        print("op: probe or edit-data.bin is missing")
        return 2
    photos = sorted([*args.photos.glob("*.jpg"), *args.photos.glob("*.JPG"), *args.photos.glob("*.jpeg")])
    if not photos:
        print("TOTAL differences: NOT RUN")
        print("op: no JPEG in --photos")
        return 2
    sys.path.insert(0, str(args.desktop))
    from PIL import Image
    from photoCulling.services.cullGrade.editing.grade import apply_grade

    photo = photos[0]
    panel = {"exposure": 10, "strength": 100}
    desk = np.asarray(apply_grade(Image.open(photo).convert("RGB"), panel))
    with tempfile.TemporaryDirectory() as tmp:
        values = Path(tmp) / "panel.json"
        out = Path(tmp) / "out.px"
        values.write_text(json.dumps(panel), encoding="utf-8")
        done = subprocess.run([args.probe, "edit-grade", str(args.data), str(photo), str(values), str(out)], capture_output=True, text=True)
        if done.returncode != 0:
            print(done.stderr.strip())
            print("TOTAL differences: 1")
            print("op: grade.apply_grade")
            return 0
        phone = read_px(out)
    if phone.shape != desk.shape:
        print(f"shape {phone.shape} != {desk.shape}")
        print("TOTAL differences: 1")
        print("op: grade.apply_grade")
        return 0
    delta = np.abs(phone.astype(np.int16) - desk.astype(np.int16))
    changed = int(np.any(delta, axis=2).sum()) if delta.ndim == 3 else int((delta != 0).sum())
    print(f"pixels ±1 or more: {changed}")
    print(f"max difference: {int(delta.max())}")
    print(f"TOTAL differences: {changed}")
    print("op: grade.apply_grade exposure 10 strength 100")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
