"""Desktop edit_source against fpk_probe edit-edit_source.

open_for_edit, raw_white, _with_bias, and _raw_edge. Synthetic JPEGs are written
here and opened by both sides. --photos adds those files on the same calls.

Pixel rule and TOTAL differences come from edit_compare_common.
"""

from __future__ import annotations

import json
import struct
import tempfile
from pathlib import Path

import numpy as np
from PIL import Image

from edit_compare_common import (
    check_f64,
    check_pixels,
    iter_photos,
    make_parser,
    print_total,
    read_px,
    require_probe,
    run_probe,
    setup_desktop,
)


def parse_open(text: str):
    lines = text.splitlines()
    if len(lines) != 3 or not lines[0].startswith("developed ") or not lines[1].startswith("source_edge ") or not lines[2].startswith("grade "):
        raise ValueError(f"open probe reply: {text!r}")
    developed = lines[0].split()[1] == "1"
    edge = int(lines[1].split()[1])
    grade = json.loads(lines[2][len("grade ") :])
    return developed, edge, grade


def grade_arg(directory: Path, name: str, grade):
    if grade is None:
        return "none"
    path = directory / f"{name}.json"
    path.write_text(json.dumps(grade), encoding="utf-8")
    return str(path)


def same_grade(diffs: list[str], name: str, desk, phone) -> None:
    if list(desk) != list(phone):
        diffs.append(f"{name}: grade keys {list(desk)} != {list(phone)}")
        return
    if desk != phone:
        diffs.append(f"{name}: grade {desk} != {phone}")


def check_white(diffs, probe, directory, raw_white, label, grade, as_shot) -> None:
    desk = raw_white(grade, as_shot)
    try:
        text = run_probe(
            probe,
            [
                "edit-edit_source",
                "white",
                grade_arg(directory, "white-" + label, grade),
                repr(float(as_shot[0])),
                repr(float(as_shot[1])),
            ],
        )
    except RuntimeError as exc:
        diffs.append(f"raw_white {label}: {exc}")
        return
    parts = text.split()
    if len(parts) != 2:
        diffs.append(f"raw_white {label}: probe reply {text!r}")
        return
    phone = [struct.unpack("<d", bytes.fromhex(part))[0] for part in parts]
    check_f64(diffs, f"raw_white {label}", list(desk), phone)


def check_bias(diffs, probe, directory, with_bias, label, grade, base) -> None:
    desk = with_bias(grade, base)
    try:
        text = run_probe(
            probe,
            ["edit-edit_source", "bias", grade_arg(directory, "bias-" + label, grade), base],
        )
    except RuntimeError as exc:
        diffs.append(f"_with_bias {label}: {exc}")
        return
    try:
        phone = json.loads(text)
    except json.JSONDecodeError:
        diffs.append(f"_with_bias {label}: probe reply {text!r}")
        return
    same_grade(diffs, f"_with_bias {label}", desk, phone)


def check_edge(diffs, probe, raw_edge, photo: Path, width: int, height: int) -> None:
    fallback = Image.new("RGB", (width, height))
    desk = raw_edge(photo, fallback)
    try:
        text = run_probe(probe, ["edit-edit_source", "edge", str(photo), str(width), str(height)])
    except RuntimeError as exc:
        diffs.append(f"_raw_edge {photo.name} {width}x{height}: {exc}")
        return
    try:
        phone = int(text.strip())
    except ValueError:
        diffs.append(f"_raw_edge {photo.name}: probe reply {text!r}")
        return
    if phone != desk:
        diffs.append(f"_raw_edge {photo.name} {width}x{height}: {desk} != {phone}")


def check_open(diffs, probe, directory, open_for_edit, photo: Path, max_edge, grade, develop, tag: str) -> None:
    desk = open_for_edit(photo, max_edge, grade, develop)
    out = directory / f"{tag}.px"
    edge_arg = "none" if max_edge is None else str(int(max_edge))
    try:
        text = run_probe(
            probe,
            [
                "edit-edit_source",
                "open",
                str(photo),
                str(out),
                edge_arg,
                grade_arg(directory, tag + "-grade", grade),
                grade_arg(directory, tag + "-develop", develop),
            ],
        )
    except RuntimeError as exc:
        diffs.append(f"open_for_edit {tag}: {exc}")
        return
    try:
        developed, edge, phone_grade = parse_open(text)
        phone = read_px(out)
    except (ValueError, OSError) as exc:
        diffs.append(f"open_for_edit {tag}: {exc}")
        return
    name = f"open_for_edit {tag}"
    if developed != desk.developed:
        diffs.append(f"{name}: developed {desk.developed} != {developed}")
    if edge != desk.source_edge:
        diffs.append(f"{name}: source_edge {desk.source_edge} != {edge}")
    same_grade(diffs, name, desk.grade, phone_grade)
    raw = photo.suffix.lower() not in {".jpg", ".jpeg", ".tif", ".tiff", ".png", ".webp"}
    if max_edge in (None, 0):
        op = "camera_look" if raw else "open_rgb"
    else:
        op = "camera_look + Image.thumbnail Lanczos" if raw else "open_rgb + Image.thumbnail Lanczos"
    check_pixels(diffs, name, np.asarray(desk.image), phone, op)


def main() -> int:
    parser = make_parser("Compare edit_source.open_for_edit, raw_white, _with_bias, and _raw_edge.")
    args = parser.parse_args()
    missing = require_probe(args.probe)
    if missing is not None:
        return missing
    setup_desktop(args.desktop)
    from photoCulling.services.cullGrade.editing.edit_source import _raw_edge, _with_bias, open_for_edit, raw_white

    diffs: list[str] = []
    whites = [
        ("none", None, (6500.0, 0.0)),
        ("empty", {}, (5500.0, 5.0)),
        ("warm100", {"warmth": 100}, (6500.0, 0.0)),
        ("warm-100", {"warmth": -100}, (2500.0, 0.0)),
        ("scale", {"warmth": 0, "tint": 10, "strength": 50}, (4000.0, 0.0)),
        ("strength0", {"strength": 0, "warmth": 40, "tint": 20}, (5000.0, 1.0)),
        ("tint-hi", {"tint": 200}, (5000.0, 100.0)),
        ("tint-lo", {"tint": -200}, (5000.0, -100.0)),
        ("missing-strength", {"warmth": 12, "tint": -3}, (5700.0, 8.0)),
        ("string-strength", {"strength": "50", "warmth": 20, "tint": 4}, (4800.0, -6.0)),
        ("null-strength", {"strength": None, "warmth": 10}, (5000.0, 0.0)),
        ("warmth0", {"warmth": 0, "tint": 0, "strength": 100}, (3200.0, -2.0)),
    ]
    biases = [
        ("none-portrait", None, "portrait"),
        ("empty-portrait", {}, "portrait"),
        ("empty-color", {}, "color"),
        ("keep", {"warmth": 30, "strength": 100}, "vivid"),
        ("order", {"saturation": 5, "contrast": 1}, "standard"),
        ("clamp-hi", {"contrast": 100, "saturation": 90}, "vivid"),
        ("clamp-lo", {"contrast": -90}, "neutral"),
        ("unknown", {"strength": 40}, "not-a-look"),
        ("half", {"warmth": 0.5}, "portrait"),
        ("adobe-standard", {"contrast": 0}, "adobe-standard"),
        ("landscape", {"dehaze": 5, "vibrance": 1}, "landscape"),
        ("embedded", {"strength": 80}, "embedded"),
    ]
    with tempfile.TemporaryDirectory(prefix="fpk-edit-source-") as tmp:
        directory = Path(tmp)
        for label, grade, as_shot in whites:
            check_white(diffs, args.probe, directory, raw_white, label, grade, as_shot)
        for label, grade, base in biases:
            check_bias(diffs, args.probe, directory, _with_bias, label, grade, base)

        made = []
        for width, height, color in ((40, 30, (120, 90, 60)), (8, 8, (10, 20, 30)), (100, 10, (1, 2, 3))):
            path = directory / f"synth-{width}x{height}.jpg"
            Image.new("RGB", (width, height), color).save(path, "JPEG", quality=95)
            made.append(path)
        for photo in made:
            check_edge(diffs, args.probe, _raw_edge, photo, 7, 3)
            check_edge(diffs, args.probe, _raw_edge, photo, 1, 1)

        grades = [None, {}, {"warmth": 30, "strength": 100}, {"strength": 50, "contrast": 3}]
        develops = [None, {}, {"base": "color"}, {"base": "vivid"}, {"base": "portrait"}]
        edges = [None, 0, 20, 40, 1000]
        for photo in made:
            for max_edge in edges:
                for grade in grades:
                    for develop in develops:
                        tag = f"{photo.stem}-e{max_edge}-g{json.dumps(grade, sort_keys=True)}-d{json.dumps(develop, sort_keys=True)}"
                        tag = "".join(ch if ch.isalnum() or ch in "-_" else "_" for ch in tag)
                        check_open(diffs, args.probe, directory, open_for_edit, photo, max_edge, grade, develop, tag)

        if args.photos:
            photo_path = Path(args.photos)
            if not photo_path.exists():
                diffs.append(f"photos path does not exist: {photo_path}")
            else:
                files = list(iter_photos(photo_path))
                if not files:
                    diffs.append(f"photos path has no images: {photo_path}")
                for photo in files:
                    for max_edge in (None, 1600):
                        for grade in (None, {"warmth": 10, "tint": -4, "strength": 100}):
                            for develop in ({"base": "color"}, {"base": "vivid"}):
                                tag = f"photo-{photo.stem}-e{max_edge}-g{json.dumps(grade, sort_keys=True)}-d{json.dumps(develop, sort_keys=True)}"
                                tag = "".join(ch if ch.isalnum() or ch in "-_" else "_" for ch in tag)
                                check_open(
                                    diffs, args.probe, directory, open_for_edit, photo, max_edge, grade, develop, tag
                                )

    return print_total(diffs)


if __name__ == "__main__":
    raise SystemExit(main())
