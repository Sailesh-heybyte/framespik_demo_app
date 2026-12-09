"""Step 5: local_ops.dehaze on a fixed 8x8 float image. lc_render.py has no C++ file."""
from __future__ import annotations

import argparse
import subprocess
import sys
import tempfile
from pathlib import Path

import numpy as np


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--desktop", type=Path, required=True)
    parser.add_argument("--probe", required=True)
    parser.add_argument("--presets", type=Path, default=Path(r"C:\fpk\testshots"))
    parser.add_argument("--data", type=Path, default=Path(r"C:\fpk\edit-data.bin"))
    args = parser.parse_args()
    if not Path(args.probe).is_file() or not args.data.is_file():
        print("TOTAL differences: NOT RUN")
        print("op: probe or edit-data.bin is missing")
        return 2
    sys.path.insert(0, str(args.desktop))
    from photoCulling.services.cullGrade.editing import local_ops

    ramp = np.zeros((8, 8, 3), np.float32)
    for y in range(8):
        for x in range(8):
            ramp[y, x] = (x / 7.0, y / 7.0, 0.25)
    desk = np.asarray(local_ops.dehaze(ramp, 0.5), dtype=np.float32)
    with tempfile.TemporaryDirectory() as tmp:
        out = Path(tmp) / "dehaze.f32"
        done = subprocess.run([args.probe, "edit-dehaze", str(args.data), str(out)], capture_output=True, text=True)
        if done.returncode != 0:
            print(done.stderr.strip())
            print("TOTAL differences: 1")
            print("op: local_ops.dehaze")
            return 0
        phone = np.frombuffer(out.read_bytes(), dtype=np.float32).reshape(desk.shape)
    delta = np.abs(phone.astype(np.float64) - desk.astype(np.float64))
    changed = int((delta > 0).sum())
    print(f"float values differing: {changed}")
    print(f"max difference: {float(delta.max())}")
    print(f"TOTAL differences: {changed}")
    print("op: local_ops.dehaze amount 0.5; lc_render.py was not called")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
