"""Desktop looks.py and temperature.py against the C++ probe.

Float64 results use a relative tolerance of 1e-12. Float32 curve and look-table
samples are bit-exact. Names, UUIDs, and division counts are exact.
"""

from __future__ import annotations

import struct
import sys
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent))

from edit_compare_common import (  # noqa: E402
    check_f32,
    check_f64,
    float64_bits,
    le_hex,
    make_parser,
    print_total,
    require_probe,
    run_probe,
    setup_desktop,
)

XY = (
    (0.44757, 0.40745),  # CIE A, and the last-segment / early-exit cases below
    (0.31271, 0.32902),  # D65
    (0.34567, 0.35850),  # D50
    (0.1, 0.1),  # exits on Robertson index 1
    (0.2, 0.5),
    (0.5, 0.4),
    (0.33, 0.33),
    (0.7, 0.3),  # exits on the last Robertson row with a positive dt
    (0.25, 0.25),
    (0.15, 0.7),
)
TEMPERATURES = (1000, 2000, 2300, 2856, 4000, 5500, 6504, 8000, 9000, 10000, 15000, 50000, 100000, 0, -5)
TINTS = (-3000, -60, -1, 0, 1, 25, 50, 120, 3000)
GRID_TEMPERATURES = (2300, 2856, 4000, 5500, 6504, 9000, 15000)
GRID_TINTS = (-60, 0, 25, 120)
PROFILE_IDS = (
    "",
    "standard",
    "adobe-standard",
    "Standard",
    "standard ",
    "color",
    "adobe-color",
    "landscape",
    "monochrome",
    "neutral",
    "portrait",
    "vivid",
    "embedded",
    "color ",
    "B952C231111CD8E0ECCF14B86BAA7077",
)


def hex_to_f64(text: str) -> float:
    raw = bytes.fromhex(text.strip())
    if len(raw) != 8:
        raise ValueError(f"float64 hex length {len(raw)}")
    return struct.unpack("<d", raw)[0]


def call_probe(diffs: list[str], name: str, probe, args: list[str]) -> str | None:
    try:
        return run_probe(probe, args)
    except RuntimeError as exc:
        diffs.append(f"{name}: {exc}")
        return None


def check_pair(diffs: list[str], name: str, desk, phone_text: str | None) -> None:
    if phone_text is None:
        return
    parts = phone_text.split()
    if len(parts) != 2:
        diffs.append(f"{name}: probe pair {phone_text!r}")
        return
    try:
        phone = (hex_to_f64(parts[0]), hex_to_f64(parts[1]))
    except ValueError as exc:
        diffs.append(f"{name}: {exc}")
        return
    check_f64(diffs, f"{name}[0]", desk[0], phone[0])
    check_f64(diffs, f"{name}[1]", desk[1], phone[1])


def temperature_pairs():
    found = []
    seen = set()

    def add(temperature, tint):
        key = (float(temperature), float(tint))
        if key in seen:
            return
        seen.add(key)
        found.append(key)

    for temperature in TEMPERATURES:
        add(temperature, 0)
    for temperature in (2000, 5500, 50000):
        for tint in TINTS:
            add(temperature, tint)
    for temperature in GRID_TEMPERATURES:
        for tint in GRID_TINTS:
            add(temperature, tint)
    return found


def compare_constants(diffs, probe, tint_scale, min_temperature, max_temperature) -> None:
    text = call_probe(diffs, "constants", probe, ["edit-looks-temperature", "constants"])
    if text is None:
        return
    parts = text.split()
    if len(parts) != 3:
        diffs.append(f"constants: probe {text!r}")
        return
    try:
        phone = [hex_to_f64(part) for part in parts]
    except ValueError as exc:
        diffs.append(f"constants: {exc}")
        return
    check_f64(diffs, "TINT_SCALE", tint_scale, phone[0])
    check_f64(diffs, "MIN_TEMPERATURE", min_temperature, phone[1])
    check_f64(diffs, "MAX_TEMPERATURE", max_temperature, phone[2])


def compare_raw_looks_get(diffs, probe, raw_looks) -> None:
    for profile_id in PROFILE_IDS:
        name = f"RAW_LOOKS.get({profile_id!r})"
        text = call_probe(diffs, name, probe, ["edit-looks-temperature", "raw-looks-get", profile_id])
        if text is None:
            continue
        named = raw_looks.get(profile_id)
        lines = text.strip().splitlines()
        if named is None:
            if lines != ["none"]:
                diffs.append(f"{name}: desktop missing, probe {text!r}")
            continue
        if lines != [f"name {named[0]}", f"uuid {named[1]}"]:
            diffs.append(f"{name}: desktop {named!r}, probe {text!r}")


def compare_raw_look(diffs, probe, raw_look) -> None:
    for profile_id in PROFILE_IDS:
        name = f"raw_look({profile_id!r})"
        try:
            desk = raw_look(profile_id)
        except Exception as exc:
            diffs.append(f"{name}: desktop {exc}")
            continue
        text = call_probe(diffs, name, probe, ["edit-looks-temperature", "raw-look", profile_id])
        if text is None:
            continue
        phone = text.strip().splitlines()
        if desk is None:
            if phone != ["none"]:
                diffs.append(f"{name}: desktop None, probe {phone!r}")
            continue
        if phone == ["none"]:
            diffs.append(f"{name}: desktop profile {desk.camera_profile!r}, probe none")
            continue
        if not phone or phone[0] != f"profile {desk.camera_profile}":
            diffs.append(f"{name}: camera profile desktop {desk.camera_profile!r}, probe {phone[:1]!r}")
            continue
        if len(phone) < 3 or not phone[1].startswith("look "):
            diffs.append(f"{name}: probe missing look line {phone!r}")
            continue
        table = desk.look_table
        cursor = 2
        if table is None:
            if phone[1] != "look 0":
                diffs.append(f"{name}: desktop look table None, probe {phone[1]!r}")
                continue
        else:
            if phone[1] != "look 1":
                diffs.append(f"{name}: desktop look table, probe {phone[1]!r}")
                continue
            if table.deltas.dtype != np.float32:
                diffs.append(f"{name}: desktop deltas dtype {table.deltas.dtype}, op: edit_profiles._table")
            try:
                hue, sat, val, encoded = (int(part) for part in phone[2].split())
                amount_a, amount_b = phone[3].split()
                deltas = phone[4]
                min_amount = hex_to_f64(amount_a)
                max_amount = hex_to_f64(amount_b)
            except (IndexError, ValueError) as exc:
                diffs.append(f"{name}: look table {exc}")
                continue
            if (hue, sat, val, encoded) != (
                table.hue_divisions,
                table.sat_divisions,
                table.val_divisions,
                1 if table.srgb_encoded else 0,
            ):
                diffs.append(f"{name}: look divisions or srgb flag differ")
            check_f64(diffs, f"{name} min_amount", table.min_amount, min_amount)
            check_f64(diffs, f"{name} max_amount", table.max_amount, max_amount)
            check_f32(diffs, f"{name} deltas", le_hex(table.deltas, np.float32), deltas)
            cursor = 5
        if cursor >= len(phone) or not phone[cursor].startswith("curve"):
            diffs.append(f"{name}: probe missing curve")
            continue
        curve = desk.curve
        if curve is None:
            if phone[cursor] != "curve 0":
                diffs.append(f"{name}: desktop curve None, probe {phone[cursor]!r}")
            continue
        if phone[cursor] != "curve 1":
            diffs.append(f"{name}: desktop curve, probe {phone[cursor]!r}")
            continue
        if curve.dtype != np.float32:
            diffs.append(f"{name}: desktop curve dtype {curve.dtype}, op: curves.spline_table")
        phone_hex = phone[cursor + 1] if cursor + 1 < len(phone) else ""
        check_f32(diffs, f"{name} curve", le_hex(curve, np.float32), phone_hex)


def main() -> int:
    args = make_parser("looks.py and temperature.py against the C++ probe").parse_args()
    missing = require_probe(args.probe)
    if missing is not None:
        return missing
    setup_desktop(args.desktop)
    from photoCulling.services.cullGrade.editing.camera_raw.looks import raw_look
    from photoCulling.services.cullGrade.editing.camera_raw.temperature import (
        MAX_TEMPERATURE,
        MIN_TEMPERATURE,
        TINT_SCALE,
        temperature_to_xy,
        xy_to_temperature,
    )
    from photoCulling.services.cullGrade.editing.edit_profiles import RAW_LOOKS

    diffs: list[str] = []
    probe = args.probe
    compare_constants(diffs, probe, TINT_SCALE, MIN_TEMPERATURE, MAX_TEMPERATURE)
    compare_raw_looks_get(diffs, probe, RAW_LOOKS)
    compare_raw_look(diffs, probe, raw_look)

    xy_inputs = list(XY)
    for temperature, tint in temperature_pairs():
        name = f"temperature_to_xy({temperature!r}, {tint!r})"
        try:
            desk = temperature_to_xy(temperature, tint)
        except Exception as exc:
            diffs.append(f"{name}: desktop {exc}")
            continue
        phone = call_probe(
            diffs,
            name,
            probe,
            ["edit-looks-temperature", "temperature-to-xy", float64_bits(temperature), float64_bits(tint)],
        )
        check_pair(diffs, name, desk, phone)
        xy_inputs.append(desk)

    seen_xy = set()
    for x, y in xy_inputs:
        key = (float(x), float(y))
        if key in seen_xy:
            continue
        seen_xy.add(key)
        name = f"xy_to_temperature({x!r}, {y!r})"
        try:
            desk = xy_to_temperature(x, y)
        except Exception as exc:
            diffs.append(f"{name}: desktop {exc}")
            continue
        phone = call_probe(
            diffs,
            name,
            probe,
            ["edit-looks-temperature", "xy-to-temperature", float64_bits(x), float64_bits(y)],
        )
        check_pair(diffs, name, desk, phone)
    return print_total(diffs)


if __name__ == "__main__":
    sys.exit(main())
