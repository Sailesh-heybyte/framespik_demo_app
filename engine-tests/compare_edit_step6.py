"""Step 6: edit_source.open_for_edit on one JPEG, before any grade."""
from __future__ import annotations

import argparse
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
    args = parser.parse_args()
    if not Path(args.probe).is_file():
        print("TOTAL differences: NOT RUN")
        print("op: probe is missing")
        return 2
    photos = sorted([*args.photos.glob("*.jpg"), *args.photos.glob("*.JPG")])
    if not photos:
        print("TOTAL differences: NOT RUN")
        print("op: no JPEG in --photos")
        return 2
    sys.path.insert(0, str(args.desktop))
    from photoCulling.services.cullGrade.editing.edit_source import open_for_edit

    photo = photos[0]
    desk = np.asarray(open_for_edit(photo, None, None, None).image)
    with tempfile.TemporaryDirectory() as tmp:
        out = Path(tmp) / "open.px"
        done = subprocess.run([args.probe, "edit-open", str(photo), str(out)], capture_output=True, text=True)
        if done.returncode != 0:
            print(done.stderr.strip())
            print("TOTAL differences: 1")
            print("op: edit_source.open_for_edit")
            return 0
        phone = read_px(out)
    if phone.shape != desk.shape:
        print(f"shape {phone.shape} != {desk.shape}")
        print("TOTAL differences: 1")
        return 0
    delta = np.abs(phone.astype(np.int16) - desk.astype(np.int16))
    changed = int(np.any(delta, axis=2).sum())
    print(f"pixels differing: {changed}")
    print(f"max difference: {int(delta.max()) if delta.size else 0}")
    print(f"TOTAL differences: {changed}")
    print("op: edit_source.open_for_edit JPEG")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
