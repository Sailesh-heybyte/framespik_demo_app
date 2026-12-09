"""Desktop `_colour` against `fpk_probe edit-auto-colour`.

`_render` is replaced with the same float32 image on the desktop side. The probe
runs the body of `_colour` on those pixels (`colourOnRender`). `colour()` itself
calls `render`, which is declared for the integrator and is not what this
script executes.

The sky assignment at auto_settings.py:1988 is applied on both sides when the
case has an intent. "-" skips it.

Pixel rule does not apply: the result is slider ints and one float64 mean.
Ints are exact. The mean is float64, compared at 1e-12 relative.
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
    require_probe,
    run_probe,
    setup_desktop,
    write_px,
)


def _mean(auto_settings, rendered, skin):
    lab = auto_settings._lab(rendered)
    chroma = np.hypot(lab[..., 1], lab[..., 2])
    keep = rendered.mean(axis=2) > 0.06
    if skin is not None:
        keep = keep & ~skin
    if int(keep.sum()) > 100:
        return float(chroma[keep].mean())
    return float(chroma.mean())


def _desktop(auto_settings, rendered, reading, values, skin, intent):
    rendered = np.ascontiguousarray(rendered, dtype=np.float32)
    image = Image.new("RGB", (rendered.shape[1], rendered.shape[0]))
    work = auto_settings.WorkCopy(
        image=image, face_mask=None, bias={}, develop="", skin_mask=skin,
    )
    scene = auto_settings.SceneReading(
        scene=reading["scene"],
        tags=list(reading.get("tags") or []),
        faces=int(reading.get("faces") or 0),
        light=reading.get("light") or "daylight",
        dominant=reading.get("dominant") or "",
    )
    held = {"img": rendered}

    def fake_render(work, values, hsl=None, held=held):
        return held["img"]

    original = auto_settings._render
    auto_settings._render = fake_render
    try:
        out, hsl = auto_settings._colour(work, dict(values), scene)
    finally:
        auto_settings._render = original
    if intent is not None and (
        intent != "low"
        and scene.scene in ("landscape", "sunset", "general")
        and "sky" in scene.tags
        and scene.light != "stage"
    ):
        hsl["blue"] = {"hue": 0, "saturation": 8, "luminance": -10}
    return out, hsl, _mean(auto_settings, rendered, skin)


def _hex_f64(text):
    return struct.unpack("<d", bytes.fromhex(text))[0]


def _phone(text):
    mean = None
    vibrance = None
    saturation = None
    values = []
    hsl = []
    nvalues = None
    nhsl = None
    for line in text.splitlines():
        if not line:
            continue
        parts = line.split()
        kind = parts[0]
        if kind == "mean" and len(parts) == 2:
            mean = _hex_f64(parts[1])
        elif kind == "vibrance" and len(parts) == 2:
            vibrance = int(parts[1])
        elif kind == "saturation" and len(parts) == 2:
            saturation = None if parts[1] == "-" else int(parts[1])
        elif kind == "nvalues" and len(parts) == 2:
            nvalues = int(parts[1])
        elif kind == "value" and len(parts) == 4:
            key, form, raw = parts[1], parts[2], parts[3]
            number = int(raw) if form == "i" else _hex_f64(raw)
            values.append((key, number, form == "i"))
        elif kind == "nhsl" and len(parts) == 2:
            nhsl = int(parts[1])
        elif kind == "hsl" and len(parts) == 5:
            hsl.append((parts[1], int(parts[2]), int(parts[3]), int(parts[4])))
        else:
            raise ValueError(f"probe line {line!r}")
    if mean is None or vibrance is None or nvalues is None or nhsl is None:
        raise ValueError("probe output is missing a field")
    if len(values) != nvalues or len(hsl) != nhsl:
        raise ValueError("probe counts do not match the rows")
    return mean, vibrance, saturation, values, hsl


def _solid(height, width, rgb):
    image = np.empty((height, width, 3), np.float32)
    image[..., 0] = np.float32(rgb[0])
    image[..., 1] = np.float32(rgb[1])
    image[..., 2] = np.float32(rgb[2])
    return image


def _cases():
    grey = _solid(30, 40, (0.45, 0.45, 0.45))
    red = _solid(30, 40, (0.95, 0.0, 0.0))
    green = _solid(30, 40, (0.0, 0.8, 0.2))
    dark = _solid(30, 40, (0.02, 0.02, 0.02))
    quiet = _solid(30, 40, (0.3, 0.3, 0.3))
    half = np.full((30, 40, 3), 0.2, np.float32)
    half[:15, :, 0] = np.float32(0.9)
    skin = np.zeros(half.shape[:2], dtype=bool)
    skin[:15, :] = True
    tiny = np.full((8, 8, 3), 0.5, np.float32)
    tiny[:2, :, 0] = np.float32(0.95)
    tiny_skin = np.zeros((8, 8), dtype=bool)
    tiny_skin[:2, :] = True
    # 120 pixels, 20 masked: keep count is 100, so the full-frame mean is the one used.
    edge = np.full((12, 10, 3), 0.4, np.float32)
    edge[:2] = np.float32((0.9, 0.1, 0.1))
    edge_skin = np.zeros((12, 10), dtype=bool)
    edge_skin[:2] = True
    # 121 pixels, 20 masked: keep count is 101, so the masked mean is the one used.
    over_keep = np.full((11, 11, 3), 0.4, np.float32)
    over_keep[:2, :10] = np.float32((0.9, 0.1, 0.1))
    over_skin = np.zeros((11, 11), dtype=bool)
    over_skin[:2, :10] = True
    at_thr = np.full((30, 30, 3), np.float32(0.985), np.float32)
    clip = np.full((100, 100, 3), 0.5, np.float32)
    clip[:1, :100] = np.float32(0.99)
    clip_over = clip.copy()
    clip_over[1, 0] = np.float32(0.99)
    hot = np.full((40, 40, 3), 0.99, np.float32)
    hot[..., 0] = np.float32(1.0)
    cases = [
        ("grey", grey, {"scene": "general", "light": "daylight"}, {}, None, None),
        ("faces", grey, {"scene": "general", "light": "daylight", "faces": 2}, {}, None, None),
        ("green", green, {"scene": "landscape", "light": "daylight"}, {}, None, None),
        ("red", red, {"scene": "general", "light": "daylight"}, {}, None, None),
        ("dark", dark, {"scene": "night", "light": "night"}, {}, None, None),
        ("stage-red", red, {"scene": "general", "light": "stage", "dominant": "red"}, {}, None, None),
        ("stage-quiet", quiet, {"scene": "general", "light": "stage", "dominant": "blue"}, {}, None, None),
        ("stage-threshold", at_thr, {"scene": "general", "light": "stage", "dominant": "aqua"}, {}, None, None),
        ("stage-clip-exact", clip, {"scene": "portrait", "light": "stage", "dominant": "magenta"}, {}, None, None),
        ("stage-clip-over", clip_over, {"scene": "portrait", "light": "stage", "dominant": "magenta"}, {}, None, None),
        ("hot-stage", hot, {"scene": "portrait", "light": "stage", "dominant": "orange"}, {}, None, None),
        ("skin", half, {"scene": "landscape", "light": "daylight", "faces": 1}, {}, skin, None),
        ("no-skin", half, {"scene": "landscape", "light": "daylight", "faces": 1}, {}, None, None),
        ("tiny-full-mean", tiny, {"scene": "general", "light": "daylight"}, {}, tiny_skin, None),
        ("keep-100", edge, {"scene": "general", "light": "daylight"}, {}, edge_skin, None),
        ("keep-101", over_keep, {"scene": "general", "light": "daylight"}, {}, over_skin, None),
        ("hazy", _solid(1, 101, (0.5, 0.5, 0.5)), {"scene": "hazy", "light": "daylight"}, {}, None, None),
        ("sunset", _solid(20, 20, (0.7, 0.3, 0.1)), {"scene": "sunset", "light": "warm"}, {}, None, None),
        ("loud-night", red, {"scene": "night", "light": "night"}, {}, None, None),
        ("dull-land", grey, {"scene": "landscape", "light": "daylight"}, {}, None, None),
        (
            "keep-saturation",
            grey,
            {"scene": "lowKey", "light": "warm", "faces": 3},
            {"vibrance": 99, "saturation": 7, "exposure": -1.5},
            None,
            None,
        ),
        (
            "sky",
            _solid(20, 20, (0.5, 0.5, 0.5)),
            {"scene": "landscape", "light": "daylight", "tags": ["sky"]},
            {},
            None,
            "normal",
        ),
        (
            "sky-stage",
            _solid(20, 20, (0.5, 0.5, 0.5)),
            {"scene": "landscape", "light": "stage", "dominant": "blue", "tags": ["sky"]},
            {},
            None,
            "normal",
        ),
        (
            "sky-low",
            _solid(20, 20, (0.5, 0.5, 0.5)),
            {"scene": "general", "light": "daylight", "tags": ["sky"]},
            {},
            None,
            "low",
        ),
        (
            "sky-absent",
            grey,
            {"scene": "sunset", "light": "daylight", "tags": ["people"]},
            {},
            None,
            "normal",
        ),
    ]
    return cases


def _compare_case(diffs, name, desk_values, desk_hsl, desk_mean, phone):
    mean, vibrance, saturation, values, hsl = phone
    check_f64(diffs, f"{name} mean", desk_mean, mean)
    if int(desk_values["vibrance"]) != vibrance:
        diffs.append(f"{name}: vibrance {desk_values['vibrance']} != {vibrance}")
    desk_sat = desk_values.get("saturation", None)
    if desk_sat != saturation:
        diffs.append(f"{name}: saturation {desk_sat} != {saturation}")
    phone_map = {key: (number, is_int) for key, number, is_int in values}
    if set(phone_map) != set(desk_values):
        diffs.append(f"{name}: keys {sorted(desk_values)} != {sorted(phone_map)}")
    for key, value in desk_values.items():
        if key not in phone_map or key in ("vibrance", "saturation"):
            continue
        number, is_int = phone_map[key]
        if isinstance(value, bool):
            continue
        if isinstance(value, int) and not isinstance(value, bool):
            if not is_int or int(number) != value:
                diffs.append(f"{name}: {key} {value} != {number}")
        else:
            check_f64(diffs, f"{name} {key}", float(value), float(number))
    phone_hsl = {band: {"hue": hue, "saturation": sat, "luminance": lum} for band, hue, sat, lum in hsl}
    if phone_hsl != desk_hsl:
        diffs.append(f"{name}: hsl {desk_hsl} != {phone_hsl}")


def main():
    parser = make_parser("Compare auto_settings._colour with the auto_colour probe.")
    args = parser.parse_args()
    missing = require_probe(args.probe)
    if missing is not None:
        return missing
    setup_desktop(args.desktop)
    from photoCulling.services.cullGrade.editing import auto_settings

    diffs = []
    with tempfile.TemporaryDirectory(prefix="fpk-auto-colour-") as folder:
        root = Path(folder)
        for name, rendered, reading, values, skin, intent in _cases():
            rendered = np.ascontiguousarray(rendered, dtype=np.float32)
            desk_values, desk_hsl, desk_mean = _desktop(
                auto_settings, rendered, reading, values, skin, intent,
            )
            px = root / f"{name}.px"
            write_px(px, rendered)
            reading_path = root / f"{name}.reading.json"
            reading_path.write_text(json.dumps(reading), encoding="utf-8")
            if values:
                values_path = root / f"{name}.values.json"
                values_path.write_text(json.dumps(values), encoding="utf-8")
                values_arg = str(values_path)
            else:
                values_arg = "-"
            if skin is not None:
                skin_path = root / f"{name}.skin.px"
                write_px(skin_path, skin.astype(np.uint8))
                skin_arg = str(skin_path)
            else:
                skin_arg = "-"
            intent_arg = "-" if intent is None else intent
            text = run_probe(
                args.probe,
                ["edit-auto-colour", str(px), str(reading_path), values_arg, skin_arg, intent_arg],
            )
            _compare_case(diffs, name, desk_values, desk_hsl, desk_mean, _phone(text))
    return print_total(diffs)


if __name__ == "__main__":
    raise SystemExit(main())
