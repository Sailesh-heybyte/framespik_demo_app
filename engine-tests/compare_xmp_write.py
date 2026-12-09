"""Byte-compare develop_crs packets for the 15 presets at strength 100 and 50.

Desktop: develop_crs(json.loads(panel), None) applied onto a fresh _packet([]).
Probe: ``edit-xmp <panel.json>`` prints that same packet. Strength is stored on
the panel and does not change the packet; both values are still compared.
A difference is any byte. The first differing line is printed.
"""

from __future__ import annotations

import json
import tempfile
from pathlib import Path

from edit_compare_common import make_parser, print_total, require_probe, run_probe, setup_desktop

TEST_PRESETS = (
    "A3.xmp",
    "B11.xmp",
    "B17.xmp",
    "B25.xmp",
    "B40.xmp",
    "B45.xmp",
    "Sy 4.xmp",
    "Sy 10.xmp",
    "Wedding 4.xmp",
    "Wedding 16.xmp",
)


def first_line(left: str, right: str) -> str:
    left_lines = left.splitlines(keepends=True)
    right_lines = right.splitlines(keepends=True)
    count = min(len(left_lines), len(right_lines))
    for index in range(count):
        if left_lines[index] != right_lines[index]:
            return f"line {index + 1}: desktop {left_lines[index]!r} probe {right_lines[index]!r}"
    if len(left) != len(right):
        return f"length {len(left)} != {len(right)} after {count} matching lines"
    return "bytes differ"


def main() -> int:
    parser = make_parser("develop_crs packets, 15 presets, strength 100 and 50")
    parser.set_defaults(presets=Path(r"C:\fpk\testshots"))
    args = parser.parse_args()
    missing = require_probe(args.probe)
    if missing is not None:
        return missing
    desktop = setup_desktop(args.desktop)
    from photoCulling.services.cullGrade.editing.edit_presets import parse_xmp_preset
    from photoCulling.services.cullGrade.sidecars.xmp_write import _apply_develop_fields, _packet, develop_crs

    built_in = desktop / "photoCulling" / "data" / "presets"
    files = [Path(args.presets) / name for name in TEST_PRESETS] + sorted(built_in.glob("*.xmp"))
    diffs: list[str] = []
    with tempfile.TemporaryDirectory() as tmp:
        panel_path = Path(tmp) / "panel.json"
        for path in files:
            if not path.is_file():
                diffs.append(f"{path}: file missing")
                continue
            text = path.read_text(encoding="utf-8", errors="ignore")
            preset = parse_xmp_preset(text, path.stem)
            for strength in (100, 50):
                label = f"{path.name} strength {strength}"
                values = dict(preset.values)
                values["strength"] = strength
                blob = json.dumps(values)
                panel_path.write_bytes(blob.encode("utf-8"))
                try:
                    desk = _apply_develop_fields(_packet([]), develop_crs(json.loads(blob), None))
                except Exception as error:
                    diffs.append(f"{label}: desktop {error}")
                    continue
                try:
                    phone = run_probe(args.probe, ["edit-xmp", str(panel_path)], text=False).decode("utf-8")
                except Exception as error:
                    diffs.append(f"{label}: probe {error}")
                    continue
                if phone != desk:
                    diffs.append(f"{label}: {first_line(desk, phone)}")
    return print_total(diffs)


if __name__ == "__main__":
    raise SystemExit(main())
