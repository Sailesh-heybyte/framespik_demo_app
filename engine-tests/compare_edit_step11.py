"""Step 11: the Edit screen and the upload must stay unavailable until a host compare prints 0.

This script reads source text. It does not build the app and it does not talk to a phone.
"""
from __future__ import annotations

import argparse
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--desktop", type=Path, required=True)
    parser.add_argument("--probe", required=True)
    parser.add_argument("--presets", type=Path, default=Path(r"C:\fpk\testshots"))
    parser.parse_args()
    checks = {
        ROOT / "src/screens/Edit/index.jsx": "editUnavailable",
        ROOT / "src/i18n/en.js": "Edits are not available yet, so none are uploaded.",
        ROOT / "android/app/src/main/java/com/framespik/c3/engine/Engine.kt": 'record.put("edits", "not available")',
    }
    diffs = 0
    for path, needle in checks.items():
        text = path.read_text(encoding="utf-8")
        if needle not in text:
            print(f"missing refusal text in {path.name}")
            diffs += 1
    develop = (ROOT / "android/app/src/main/java/com/framespik/c3/engine/Engine.kt").read_text(encoding="utf-8")
    start = develop.find("private fun developOne")
    body = develop[start:develop.find("fun renderCurrent", start)]
    if "editRender" in body or "editFile" in body:
        print("developOne writes an edit")
        diffs += 1
    print(f"TOTAL differences: {diffs}")
    print("op: Edit screen and upload stay unavailable; device self-test NOT RUN")
    return 0 if diffs == 0 else 1


if __name__ == "__main__":
    raise SystemExit(main())
