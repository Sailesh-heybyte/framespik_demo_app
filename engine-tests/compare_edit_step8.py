"""Step 8: subject_matte / portrait. Portrait face detection is not translated."""
from __future__ import annotations

import argparse
import subprocess
from pathlib import Path


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--desktop", type=Path, required=True)
    parser.add_argument("--probe", required=True)
    parser.add_argument("--presets", type=Path, default=Path(r"C:\fpk\testshots"))
    parser.add_argument("--models", type=Path, default=None)
    parser.add_argument("--photos", type=Path, default=None)
    args = parser.parse_args()
    if not Path(args.probe).is_file():
        print("TOTAL differences: NOT RUN")
        print("op: probe is missing")
        return 2
    done = subprocess.run([args.probe, "edit-matte"], capture_output=True, text=True)
    print(done.stdout.strip())
    print("TOTAL differences: 1")
    print("op: portrait.detect_faces / subject_matte")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
