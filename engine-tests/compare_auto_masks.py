"""subject_masks (auto_settings.py:1071) against fpk_probe edit-auto_masks.

Floats are Python floats, so they use the 1e-12 relative check. Strings, bools,
and ints must match. A shared exception name (ZeroDivisionError, ValueError) is
not a difference. There are no pixels.

The probe always passes rendered and person_box as null. One case passes both
on the desktop, which deletes them.
"""

from __future__ import annotations

import math
import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

import numpy as np

from edit_compare_common import (
    check_f64,
    float64_bits,
    make_parser,
    print_total,
    require_probe,
    run_probe,
    setup_desktop,
)


def box_arg(boxes) -> str:
    if not boxes:
        return "-"
    return ";".join(f"{x},{y},{w},{h}" for x, y, w, h in boxes)


def face_arg(value) -> str:
    if value is None:
        return "none"
    return float64_bits(value)


def cases():
    shade = math.nextafter(0.16, 0.0)
    above = math.nextafter(0.16, 1.0)
    rows = [
        ("empty", [], (1000, 800), "portrait", "daylight", None),
        ("one", [(100, 80, 60, 70)], (1000, 800), "portrait", "daylight", None),
        ("stage", [(100, 80, 60, 70)], (1000, 800), "portrait", "stage", None),
        ("shade", [(100, 80, 60, 70)], (1000, 800), "portrait", "daylight", 0.15),
        ("at016", [(100, 80, 60, 70)], (1000, 800), "portrait", "daylight", 0.16),
        ("just_under", [(100, 80, 60, 70)], (1000, 800), "group", "daylight", shade),
        ("just_over", [(100, 80, 60, 70)], (1000, 800), "group", "night", above),
        ("zero_face", [(100, 80, 60, 70)], (1000, 800), "portrait", "daylight", 0.0),
        ("neg_face", [(100, 80, 60, 70)], (1000, 800), "portrait", "warm", -0.01),
        ("nan_face", [(100, 80, 60, 70)], (1000, 800), "portrait", "daylight", float("nan")),
        ("pos_inf", [(100, 80, 60, 70)], (1000, 800), "portrait", "daylight", float("inf")),
        ("neg_inf", [(100, 80, 60, 70)], (1000, 800), "portrait", "daylight", float("-inf")),
        ("stage_shade", [(100, 80, 60, 70)], (1000, 800), "portrait", "stage", 0.1),
        ("tiny", [(10, 10, 5, 5)], (4000, 3000), "landscape", "daylight", None),
        ("span_eq", [(0, 10, 1, 40)], (400, 30), "portrait", "daylight", None),
        ("span_under", [(5, 10, 1, 40)], (400, 30), "portrait", "daylight", None),
        ("group", [(10, 20, 100, 80), (500, 40, 30, 30), (900, 50, 90, 85)], (2000, 3000), "group", "night", None),
        ("cover", [(0, 0, 900, 200)], (1000, 1000), "portrait", "daylight", None),
        ("clamp", [(0, 0, 100, 500)], (800, 2000), "backlit", "mixed", None),
        ("negative", [(-50, -20, 40, 50)], (800, 600), "portrait", "warm", None),
        ("half_1", [(1, 10, 6, 40)], (200, 64), "portrait", "daylight", None),
        ("half_9", [(9, 10, 6, 40)], (200, 64), "portrait", "daylight", None),
        ("half_17", [(17, 10, 6, 40)], (200, 64), "landscape", "daylight", None),
        ("keep35", [(500, 100, 400, 400), (0, 100, 200, 280)], (4000, 6000), "group", "daylight", None),
        ("drop35", [(500, 100, 400, 400), (0, 100, 200, 279)], (4000, 6000), "group", "daylight", None),
        ("zero_w", [(10, 10, 0, 40), (100, 80, 60, 70)], (1000, 800), "portrait", "daylight", None),
        ("empty_light", [(100, 80, 60, 70)], (1000, 800), "portrait", "", None),
        ("neg_shape", [(100, 80, 60, 70)], (-100, 500), "portrait", "daylight", None),
        ("scene_a", [(100, 80, 60, 70)], (1000, 800), "landscape", "night", None),
        ("scene_b", [(100, 80, 60, 70)], (1000, 800), "sunset", "night", None),
        ("width0", [(1, 1, 2, 2)], (10, 0), "portrait", "daylight", None),
        ("height0", [(1, 1, 2, 2)], (0, 10), "portrait", "daylight", None),
        ("neg_area", [(-5, 10, -8, 4)], (100, 100), "portrait", "daylight", None),
        ("empty_and_zero", [], (0, 0), "portrait", "daylight", None),
    ]
    out = []
    for name, boxes, shape, scene, light, face in rows:
        out.append(
            {
                "id": name,
                "boxes": boxes,
                "shape": shape,
                "scene": scene,
                "light": light,
                "face": face,
                "rendered": False,
                "person": False,
            }
        )
    out.append(
        {
            "id": "ignored",
            "boxes": [(100, 80, 60, 70)],
            "shape": (1000, 800),
            "scene": "portrait",
            "light": "daylight",
            "face": None,
            "rendered": True,
            "person": True,
        }
    )
    return out


def parse_probe(text: str) -> list[dict]:
    lines = text.splitlines()
    if not lines or not lines[0].startswith("count "):
        raise ValueError(f"probe header {text!r}")
    count = int(lines[0].split()[1])
    keys = (
        "name",
        "kind",
        "left",
        "top",
        "right",
        "bottom",
        "feather",
        "inverted",
        "exposure",
        "saturation",
        "warmth",
    )
    rows = []
    index = 1
    for _ in range(count):
        item = {}
        for key in keys:
            if index >= len(lines):
                raise ValueError("short probe")
            head, sep, rest = lines[index].partition(" ")
            if head != key or sep != " ":
                raise ValueError(f"want {key} got {lines[index]!r}")
            item[key] = rest
            index += 1
        rows.append(
            {
                "name": item["name"],
                "kind": item["kind"],
                "left": struct.unpack("<d", bytes.fromhex(item["left"]))[0],
                "top": struct.unpack("<d", bytes.fromhex(item["top"]))[0],
                "right": struct.unpack("<d", bytes.fromhex(item["right"]))[0],
                "bottom": struct.unpack("<d", bytes.fromhex(item["bottom"]))[0],
                "feather": int(item["feather"]),
                "inverted": item["inverted"] == "1",
                "exposure": struct.unpack("<d", bytes.fromhex(item["exposure"]))[0],
                "saturation": int(item["saturation"]),
                "warmth": int(item["warmth"]),
            }
        )
    if index != len(lines):
        raise ValueError("extra probe lines")
    if len(rows) != count:
        raise ValueError("count")
    return rows


def compare_masks(diffs: list[str], name: str, desk, phone) -> None:
    if len(desk) != len(phone):
        diffs.append(f"{name}: count {len(desk)} != {len(phone)}")
        return
    for index, (left, right) in enumerate(zip(desk, phone)):
        prefix = f"{name}[{index}]"
        for key in ("name", "kind", "feather", "inverted", "saturation", "warmth"):
            if left[key] != right[key]:
                diffs.append(f"{prefix}.{key}: {left[key]!r} != {right[key]!r}")
        for key in ("left", "top", "right", "bottom", "exposure"):
            check_f64(diffs, f"{prefix}.{key}", left[key], right[key])


def main() -> int:
    parser = make_parser("subject_masks against edit-auto_masks")
    args = parser.parse_args()
    setup_desktop(args.desktop)
    missing = require_probe(args.probe)
    if missing is not None:
        return missing

    from photoCulling.services.cullGrade.editing.auto_settings import SceneReading, subject_masks

    diffs: list[str] = []
    for case in cases():
        name = case["id"]
        reading = SceneReading(scene=case["scene"], light=case["light"])
        rendered = None
        person = None
        if case["rendered"]:
            rendered = np.arange(12, dtype=np.float32).reshape(2, 2, 3)
        if case["person"]:
            person = {"left": 0.1, "top": 0.2, "right": 0.3, "bottom": 0.4, "feather": 70}
        desk = None
        desk_err = None
        try:
            desk = subject_masks(case["boxes"], case["shape"], reading, case["face"], rendered, person)
        except Exception as exc:
            desk_err = type(exc).__name__
        phone = None
        phone_err = None
        try:
            text = run_probe(
                args.probe,
                [
                    "edit-auto_masks",
                    str(case["shape"][0]),
                    str(case["shape"][1]),
                    case["scene"],
                    case["light"],
                    face_arg(case["face"]),
                    box_arg(case["boxes"]),
                ],
            )
            phone = parse_probe(text)
        except RuntimeError as exc:
            phone_err = str(exc)
        except ValueError as exc:
            phone_err = f"parse {exc}"
        if desk_err or phone_err:
            if desk_err and phone_err and desk_err in phone_err:
                continue
            diffs.append(f"{name}: desktop {desk_err} probe {phone_err}")
            continue
        compare_masks(diffs, name, desk, phone)
    return print_total(diffs)


if __name__ == "__main__":
    raise SystemExit(main())
