"""Desktop auto_settings.balance against `fpk_probe edit-auto-balance`.

Ints (warmth, tint, hue-gap is not an int) are exact. Cast values are the
Python floats balance returns, compared at 1e-12 relative. Grey masks are
decisions: every pixel must match. A ±1 there is a difference.

Balance renders through apply_grade. A warmth or tint difference on those
cases is reported as-is; this script does not loosen the rule.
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
    make_parser,
    print_total,
    read_px,
    require_probe,
    run_probe,
    setup_desktop,
    write_px,
)

CAST_KEYS = ("warm", "green", "skin", "skinAlong", "skinHue", "skinChroma")


def frame():
    rgb = np.empty((48, 64, 3), np.float32)
    rgb[:16] = np.array((0.55, 0.54, 0.52), np.float32)
    rgb[16:] = np.array((0.45, 0.42, 0.30), np.float32)
    return np.ascontiguousarray(rgb)


def as_u8(rgb):
    scaled = np.clip(rgb, 0.0, 1.0) * np.float32(255.0)
    return np.ascontiguousarray(scaled.astype(np.uint8))


def masks():
    grey = np.zeros((48, 64), np.uint8)
    grey[:16] = 1
    skin = np.zeros((48, 64), np.uint8)
    skin[12:28, 22:42] = 1
    return grey, skin


def as_bool(mask):
    if mask is None:
        return None
    return np.ascontiguousarray(mask).astype(bool)


def hex_f64(text):
    return struct.unpack("<d", bytes.fromhex(text.strip()))[0]


def parse_rows(text):
    rows = {}
    for line in text.splitlines():
        line = line.strip()
        if not line:
            continue
        key, value = line.split(None, 1)
        rows[key] = value
    return rows


def probe_text(probe, args, name, diffs):
    try:
        return run_probe(probe, args)
    except Exception as ex:
        diffs.append(f"{name}: probe {ex}")
        return None


def write_case(folder, name, payload):
    path = folder / f"{name}.json"
    path.write_text(json.dumps(payload), encoding="utf-8")
    return path


def compare_cast(diffs, name, desk, phone_rows):
    present = {key for key in CAST_KEYS if key in phone_rows}
    extra = set(phone_rows) - set(CAST_KEYS) - {"warmth", "tint", "count"}
    if extra:
        diffs.append(f"{name}: probe keys {sorted(extra)}")
    if set(desk) != present:
        diffs.append(f"{name}: cast keys desktop {sorted(desk)} probe {sorted(present)}")
    for key in CAST_KEYS:
        if key in desk and key in phone_rows:
            check_f64(diffs, f"{name} {key}", desk[key], hex_f64(phone_rows[key]))


def compare_sliders(diffs, name, desk_warm, desk_tint, desk_cast, phone_rows):
    if phone_rows is None:
        return
    try:
        warm = int(phone_rows["warmth"])
        tint = int(phone_rows["tint"])
    except (KeyError, ValueError) as ex:
        diffs.append(f"{name}: slider line {ex}")
        return
    if warm != desk_warm or tint != desk_tint:
        diffs.append(f"{name}: warmth/tint desktop {(desk_warm, desk_tint)} probe {(warm, tint)}")
    compare_cast(diffs, name, desk_cast, phone_rows)


def main():
    parser = make_parser("compare auto_settings.balance")
    args = parser.parse_args()
    missing = require_probe(args.probe)
    if missing is not None:
        return missing
    setup_desktop(args.desktop)
    from photoCulling.services.cullGrade.editing.auto_settings import (
        SceneReading,
        WorkCopy,
        _cast,
        _grey_pixels,
        _hue_gap,
        balance,
        neutral_balance,
    )

    diffs = []
    rgb = frame()
    image = as_u8(rgb)
    grey, skin = masks()
    exclude = np.zeros((48, 64), np.uint8)
    exclude[:8, :8] = 1

    hues = (-10.0, 0.0, 50.0, 180.0, 359.0, 400.0, 49.04808105893061, -180.0)
    for hue in hues:
        text = probe_text(args.probe, ["edit-auto-balance", "hue-gap", repr(hue)], f"hue-gap {hue}", diffs)
        if text is None:
            continue
        try:
            phone = hex_f64(text)
        except Exception as ex:
            diffs.append(f"hue-gap {hue}: {ex}")
            continue
        check_f64(diffs, f"hue-gap {hue}", _hue_gap(hue), phone)

    with tempfile.TemporaryDirectory(prefix="fpk-balance-") as tmp:
        folder = Path(tmp)
        write_px(folder / "rgb.px", rgb)
        write_px(folder / "image.px", image)
        write_px(folder / "grey.px", grey)
        write_px(folder / "skin.px", skin)
        write_px(folder / "exclude.px", exclude)
        rgb_px = (folder / "rgb.px").as_posix()
        image_px = (folder / "image.px").as_posix()
        grey_px = (folder / "grey.px").as_posix()
        skin_px = (folder / "skin.px").as_posix()
        exclude_px = (folder / "exclude.px").as_posix()

        def grey_case(name, drop):
            out = folder / f"{name}.px"
            payload = {"op": "grey", "rgb": rgb_px, "out": out.as_posix()}
            if drop is not None:
                payload["exclude"] = exclude_px
            case = write_case(folder, name, payload)
            text = probe_text(args.probe, ["edit-auto-balance", "case", str(case)], name, diffs)
            if text is None:
                return
            desk = _grey_pixels(rgb, None if drop is None else as_bool(drop))
            phone = read_px(out)
            desk_u8 = np.ascontiguousarray(desk.astype(np.uint8))
            if phone.shape != desk_u8.shape or phone.dtype != np.uint8 or not np.array_equal(phone, desk_u8):
                diffs.append(f"{name}: grey mask differs, op: _grey_pixels")
                return
            rows = parse_rows(text)
            if rows.get("count") != str(int(desk.sum())):
                diffs.append(f"{name}: count desktop {int(desk.sum())} probe {rows.get('count')}")

        grey_case("grey", None)
        grey_case("grey-exclude", exclude)

        def cast_case(name, grey_mask, skin_mask):
            payload = {"op": "cast", "rgb": rgb_px}
            if grey_mask is not None:
                payload["grey"] = grey_px
            if skin_mask is not None:
                payload["skin"] = skin_px
            case = write_case(folder, name, payload)
            text = probe_text(args.probe, ["edit-auto-balance", "case", str(case)], name, diffs)
            if text is None:
                return
            work = WorkCopy(
                image=Image.fromarray(image, "RGB"),
                face_mask=None,
                bias={},
                develop="",
                grey_mask=as_bool(grey_mask),
                skin_mask=as_bool(skin_mask),
            )
            compare_cast(diffs, name, _cast(rgb, work), parse_rows(text))

        cast_case("cast-empty", None, None)
        cast_case("cast-grey", grey, None)
        cast_case("cast-skin", None, skin)
        cast_case("cast-both", grey, skin)

        def balance_case(name, scene, light, grey_mask, skin_mask, anchor=None, values=None):
            payload = {
                "op": "balance",
                "image": image_px,
                "scene": scene,
                "light": light,
                "values": {} if values is None else values,
            }
            if grey_mask is not None:
                payload["grey"] = grey_px
            if skin_mask is not None:
                payload["skin"] = skin_px
            if anchor is not None:
                payload["anchor"] = [anchor[0], anchor[1]]
            case = write_case(folder, name, payload)
            text = probe_text(args.probe, ["edit-auto-balance", "case", str(case)], name, diffs)
            reading = SceneReading(scene=scene, light=light)
            work = WorkCopy(
                image=Image.fromarray(image, "RGB"),
                face_mask=None,
                bias={},
                develop="",
                grey_mask=as_bool(grey_mask),
                skin_mask=as_bool(skin_mask),
            )
            desk_values = {} if values is None else dict(values)
            warm, tint, cast = balance(work, reading, desk_values, anchor)
            compare_sliders(diffs, name, warm, tint, cast, None if text is None else parse_rows(text))

        balance_case("balance-empty", "general", "daylight", None, None)
        balance_case("balance-grey", "general", "daylight", grey, None, values={"exposure": 0.0})
        balance_case("balance-skin", "portrait", "daylight", None, skin)
        balance_case("balance-both", "portrait", "daylight", grey, skin, values={"exposure": 0.0})
        balance_case("balance-general", "general", "daylight", grey, skin)
        balance_case("balance-sunset", "sunset", "warm", grey, skin, anchor=(5.0, -1.0))
        balance_case("balance-stage", "portrait", "stage", grey, skin)
        balance_case("balance-mixed", "group", "mixed", grey, skin)
        balance_case("balance-indoor", "indoorWarm", "daylight", grey, skin)
        balance_case("balance-anchor-out", "portrait", "daylight", grey, skin, anchor=(40.0, 20.0))
        balance_case("balance-backlit", "backlit", "daylight", grey, skin)

        neutral_case = write_case(
            folder,
            "neutral",
            {"op": "neutral", "rgb": rgb_px, "scene": "portrait", "light": "daylight"},
        )
        text = probe_text(args.probe, ["edit-auto-balance", "case", str(neutral_case)], "neutral", diffs)
        warm, tint = neutral_balance(rgb, SceneReading(scene="portrait", light="daylight"))
        if text is not None:
            rows = parse_rows(text)
            try:
                phone = (int(rows["warmth"]), int(rows["tint"]))
            except (KeyError, ValueError) as ex:
                diffs.append(f"neutral: {ex}")
            else:
                if phone != (warm, tint):
                    diffs.append(f"neutral: desktop {(warm, tint)} probe {phone}")

    return print_total(diffs)


if __name__ == "__main__":
    raise SystemExit(main())
