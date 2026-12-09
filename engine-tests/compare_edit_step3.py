"""Step 3: one composed Lightroom table, Contrast2012 at +20."""
from __future__ import annotations

import argparse
import json
import subprocess
import sys
import tempfile
from pathlib import Path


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
    from photoCulling.services.cullGrade.editing import lr_response

    lut = lr_response.compose((("Contrast2012", 20.0),))
    if lut is None:
        print("TOTAL differences: NOT RUN")
        print("op: desktop lr_response.compose returned None (response file not loaded)")
        return 2
    with tempfile.TemporaryDirectory() as tmp:
        stages = Path(tmp) / "stages.json"
        out = Path(tmp) / "lut.f32"
        stages.write_text(json.dumps([["Contrast2012", 20]]), encoding="utf-8")
        done = subprocess.run([args.probe, "edit-compose", str(args.data), str(stages), str(out)], capture_output=True, text=True)
        if done.returncode != 0 or not out.is_file():
            print(done.stderr.strip() or "edit-compose failed")
            print("TOTAL differences: 1")
            print("op: lr_response.compose Contrast2012")
            return 0
        phone = out.read_bytes()
        desk = lut.tiles.tobytes()
        diffs = 0 if phone == desk else 1
        if diffs:
            print(f"composed table bytes {len(phone)} != {len(desk)}")
        print(f"TOTAL differences: {diffs}")
        print("op: lr_response.compose Contrast2012 +20")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
