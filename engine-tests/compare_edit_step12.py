"""Step 12 records the debug APK after Gradle. It does not compare pixels."""
from __future__ import annotations

import argparse
from pathlib import Path

APK = Path(__file__).resolve().parents[1] / "android/app/build/outputs/apk/debug/app-debug.apk"


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--desktop", type=Path, required=True)
    parser.add_argument("--probe", required=True)
    parser.add_argument("--presets", type=Path, default=Path(r"C:\fpk\testshots"))
    parser.parse_args()
    if not APK.is_file():
        print("TOTAL differences: NOT RUN")
        print("op: debug APK is not built")
        return 2
    print(f"debug apk bytes: {APK.stat().st_size}")
    print("TOTAL differences: NOT RUN")
    print("op: no phone install and no pixel compare")
    return 2


if __name__ == "__main__":
    raise SystemExit(main())
