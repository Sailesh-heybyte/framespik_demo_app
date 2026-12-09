"""Step 1: working_space, curves, crs_settings, edit_presets against desktop v5.0.3.

Panel values for the 10 test presets and the 5 built-ins must match (numbers within 1e-9).
Working-space samples and spline tables are float32 bits.
"""
from __future__ import annotations

import argparse
import json
import math
import struct
import subprocess
import sys
from pathlib import Path

import numpy as np

PANEL_TOL = 1e-9
TEST_PRESETS = (
    "A3.xmp", "B11.xmp", "B17.xmp", "B25.xmp", "B40.xmp", "B45.xmp",
    "Sy 4.xmp", "Sy 10.xmp", "Wedding 4.xmp", "Wedding 16.xmp",
)
CURVES = (
    "luma:0,0,0.25,0.4,1,1",
    "luma:0,0,1,1",
    "red:0,0,0.2,0.05,1,1;green:0,0,1,1",
    "para:-23,-74,11,-15,25,50,75",
)
SPACE = np.array(
    [[[0.0, 0.04, 0.5], [1.0, 0.2, 0.8]], [[0.003, 0.04045, 0.04046], [0.0031308, 0.5, 1.2]]],
    dtype=np.float32,
)


def bits(value) -> str:
    return struct.pack("<f", np.float32(value)).hex()


def flat_bits(array) -> str:
    return "".join(bits(value) for value in np.asarray(array, dtype=np.float32).reshape(-1))


def run_probe(probe: str, args: list[str]) -> str:
    done = subprocess.run([probe, *args], capture_output=True, text=True)
    if done.returncode != 0:
        raise RuntimeError(done.stderr.strip() or f"probe exited {done.returncode}")
    return done.stdout


def differ(path: str, left, right, out: list[str]) -> None:
    if isinstance(left, bool) or isinstance(right, bool):
        if bool(left) != bool(right):
            out.append(f"{path}: {left!r} != {right!r}")
        return
    if isinstance(left, (int, float)) and isinstance(right, (int, float)):
        if not math.isclose(float(left), float(right), rel_tol=0.0, abs_tol=PANEL_TOL):
            out.append(f"{path}: {left!r} != {right!r}")
        return
    if isinstance(left, dict) and isinstance(right, dict):
        for key in sorted(set(left) | set(right)):
            if key not in left or key not in right:
                out.append(f"{path}.{key}: missing on one side")
            else:
                differ(f"{path}.{key}", left[key], right[key], out)
        return
    if isinstance(left, list) and isinstance(right, list):
        if len(left) != len(right):
            out.append(f"{path}: length {len(left)} != {len(right)}")
            return
        for index, (a, b) in enumerate(zip(left, right)):
            differ(f"{path}[{index}]", a, b, out)
        return
    if left != right:
        out.append(f"{path}: {left!r} != {right!r}")


def panel_of(preset) -> dict:
    return {
        "name": preset.name,
        "temperature": preset.temperature,
        "tint": preset.tint,
        "values": preset.values,
    }


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--desktop", type=Path, required=True)
    parser.add_argument("--probe", required=True)
    parser.add_argument("--presets", type=Path, default=Path(r"C:\fpk\testshots"))
    args = parser.parse_args()
    probe = Path(args.probe)
    if not probe.is_file():
        print("TOTAL differences: NOT RUN")
        print(f"op: probe is missing ({probe})")
        return 2
    sys.path.insert(0, str(args.desktop))
    from photoCulling.services.cullGrade.editing import curves, edit_presets, working_space

    diffs: list[str] = []
    built_in = args.desktop / "photoCulling" / "data" / "presets"
    files = [args.presets / name for name in TEST_PRESETS] + sorted(built_in.glob("*.xmp"))
    for path in files:
        if not path.is_file():
            diffs.append(f"{path.name}: file missing")
            continue
        desk = panel_of(edit_presets.parse_xmp_preset(path.read_text(encoding="utf-8", errors="ignore"), path.stem))
        try:
            phone = json.loads(run_probe(str(probe), ["edit-preset", str(path)]))
        except (OSError, RuntimeError, json.JSONDecodeError) as error:
            diffs.append(f"{path.name}: probe {error}")
            continue
        differ(path.name, desk, phone, diffs)

    phone_space = run_probe(str(probe), ["edit-space"]).splitlines()
    wide = working_space.from_srgb(SPACE, working_space.PROPHOTO)
    expected = {
        "decode-srgb": flat_bits(working_space.decode(SPACE, working_space.SRGB)),
        "encode-srgb": flat_bits(working_space.encode(SPACE, working_space.SRGB)),
        "decode-prophoto": flat_bits(working_space.decode(SPACE, working_space.PROPHOTO)),
        "encode-prophoto": flat_bits(working_space.encode(SPACE, working_space.PROPHOTO)),
        "luma-srgb": flat_bits(working_space.luma(SPACE, working_space.SRGB)),
        "luma-prophoto": flat_bits(working_space.luma(SPACE, working_space.PROPHOTO)),
        "from-srgb": flat_bits(wide),
        "to-srgb": flat_bits(working_space.to_srgb(wide, working_space.PROPHOTO)),
    }
    seen = {}
    for line in phone_space:
        name, _, blob = line.partition(" ")
        seen[name] = blob
    for name, blob in expected.items():
        if seen.get(name) != blob:
            diffs.append(f"space.{name}: float32 bits differ")

    for text in CURVES:
        if text.startswith("para:"):
            values = [int(part) for part in text[5:].split(",")]
            tables = curves.curve_tables({}, values)
        else:
            tables = curves.curve_tables(curves.parse_curve(text))
        phone = {}
        for line in run_probe(str(probe), ["edit-curve", text]).splitlines():
            if line == "none":
                continue
            name, _, blob = line.partition(" ")
            phone[name] = blob
        desk = {name: flat_bits(table) for name, table in tables.items()}
        if set(phone) != set(desk) or any(phone[name] != desk[name] for name in desk):
            diffs.append(f"curve {text}: float32 bits differ")

    for row in diffs:
        print(row)
    print(f"TOTAL differences: {len(diffs)}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
