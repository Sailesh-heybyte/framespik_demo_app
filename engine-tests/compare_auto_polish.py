"""Compare desktop polish, finish anchor, and skin with the C++ probe.

``_polish`` and ``_skin`` render through ``apply_grade``. ``_skin_stats`` with a
float image does not. The finish block is ``auto_settings.py:1991-1997``.

Floats in the request are little-endian float64 hex, so a value such as
``round``'s ``-0.0`` keeps its sign bit. Slider ints are exact. A float the
desktop itself computed in float64 (a rounded exposure, a skin Lab triple)
is compared bit for bit: ``round`` returns one double, not a tolerance.

```
python engine-tests/compare_auto_polish.py --desktop <django> --probe <fpk_probe> [--edit-data <edit-data.bin>]
```
"""

from __future__ import annotations

import struct
import tempfile
from pathlib import Path

import numpy as np

from edit_compare_common import make_parser, not_run, print_total, require_probe, run_probe, setup_desktop, write_px


def fhex(value) -> str:
    return struct.pack("<d", float(value)).hex()


def unhex(text: str) -> float:
    return struct.unpack("<d", bytes.fromhex(text))[0]


def num_token(value) -> str:
    if type(value) is int:
        return f"i {value}"
    return f"f {fhex(value)}"


def write_request(path: Path, image: Path, spec: dict) -> None:
    lines = [
        f"image {image}",
        f"skin {spec.get('skin', '-')}",
        f"face {spec.get('face', '-')}",
        f"grey {spec.get('grey', '-')}",
        f"develop {spec.get('develop', '')}",
        f"clipped {fhex(spec.get('clipped', 0.0))}",
        f"white {1 if spec.get('white') else 0}",
        f"scene {spec.get('scene', 'general')}",
        f"light {spec.get('light', 'daylight')}",
        f"dominant {spec.get('dominant') or '-'}",
        f"faces {int(spec.get('faces', 0))}",
        f"intent {spec.get('intent', 'normal')}",
    ]
    bias = spec.get("bias") or {}
    lines.append(f"bias {len(bias)}")
    for key, value in bias.items():
        lines.append(f"{key} {num_token(value)}")
    values = spec.get("values") or {}
    lines.append(f"values {len(values)}")
    for key, value in values.items():
        lines.append(f"{key} {num_token(value)}")
    hsl = spec.get("hsl") or {}
    lines.append(f"hsl {len(hsl)}")
    for band, row in hsl.items():
        lines.append(f"{band} {int(row['hue'])} {int(row['saturation'])} {int(row['luminance'])}")
    anchor = spec.get("anchor", None)
    if anchor is None:
        lines.append("anchor -")
    else:
        lines.append(f"anchor {len(anchor)}")
        for key, value in anchor.items():
            lines.append(f"{key} f {fhex(value)}")
    target = spec.get("target", None)
    if target is None:
        lines.append("target -")
    else:
        lines.append(f"target {fhex(target[0])} {fhex(target[1])}")
    lines.append(f"shown {spec.get('shown', '-')}")
    path.write_text("\n".join(lines) + "\n", encoding="utf-8")


def parse_probe(text: str):
    lines = [line for line in text.splitlines() if line != ""]
    if not lines:
        raise ValueError("empty probe output")
    head = lines[0].split()
    if head[0] == "none":
        return None
    if head[0] == "stats":
        return [unhex(part) for part in head[1:]]
    if head[0] == "values":
        count = int(head[1])
        out = []
        for line in lines[1 : 1 + count]:
            key, kind, payload = line.split()
            if kind == "i":
                out.append((key, int(payload)))
            else:
                out.append((key, unhex(payload)))
        return out
    if head[0] == "hsl":
        count = int(head[1])
        out = []
        for line in lines[1 : 1 + count]:
            band, hue, sat, lum = line.split()
            out.append((band, int(hue), int(sat), int(lum)))
        return out
    raise ValueError(f"probe output {lines[0]!r}")


def as_items(mapping):
    rows = []
    for key, value in mapping.items():
        if type(value) is int:
            rows.append((key, value))
        else:
            rows.append((key, float(value)))
    return rows


def bits(value) -> str:
    return struct.pack("<d", float(value)).hex()


def same_number(desk, phone) -> bool:
    if type(desk) is int or type(phone) is int:
        return type(desk) is int and type(phone) is int and desk == phone
    return bits(desk) == bits(phone)


def compare_rows(diffs, label, desk, phone, op):
    if desk is None or phone is None:
        if desk is not phone:
            diffs.append(f"{label}: {phone!r} != {desk!r}, op: {op}")
        return
    # skin-stats is three floats on one line. The names are L, chroma, hue.
    if phone and isinstance(phone[0], float):
        if len(phone) != 3 or len(desk) != 3:
            diffs.append(f"{label}: length {len(phone)} != {len(desk)}, op: {op}")
            return
        phone = [("L", phone[0]), ("C", phone[1]), ("H", phone[2])]
    if len(desk) != len(phone):
        diffs.append(f"{label}: length {len(phone)} != {len(desk)}, op: {op}")
    for index, (left, right) in enumerate(zip(desk, phone)):
        if not isinstance(left, tuple) or not isinstance(right, tuple) or left[0] != right[0] or len(left) != len(right):
            diffs.append(f"{label}[{index}]: {right!r} != {left!r}, op: {op}")
            continue
        for a, b in zip(left[1:], right[1:]):
            if not same_number(a, b):
                diffs.append(f"{label}[{left[0]}]: {b!r} != {a!r}, op: {op}")


def desktop_finish(values, anchor, intent, band):
    """auto_settings.py:1991-1997, using the desktop _FINISH_BAND."""
    values = dict(values)
    if anchor and intent != "low":
        for key, target in anchor.items():
            own = float(values.get(key, 0))
            if abs(own - target) <= band[key]:
                mixed = 0.4 * own + 0.6 * target
                values[key] = round(mixed, 1) if key == "exposure" else int(round(mixed))
    return values


def main() -> int:
    parser = make_parser("Compare auto polish, finish anchor, and skin.")
    parser.add_argument("--edit-data", type=Path)
    args = parser.parse_args()
    missing = require_probe(args.probe)
    if missing is not None:
        return missing
    setup_desktop(args.desktop)
    try:
        from photoCulling.services.cullGrade.editing.auto_settings import (
            _FINISH_BAND,
            _polish,
            _skin,
            _skin_stats,
            SceneReading,
            WorkCopy,
        )
    except Exception as exc:
        return not_run(f"desktop import failed ({exc})")
    from PIL import Image

    diffs: list[str] = []
    blob = [str(args.edit_data)] if args.edit_data else []

    def run_case(label, mode, image, spec, desk, op):
        try:
            with tempfile.TemporaryDirectory() as tmp:
                root = Path(tmp)
                image_path = root / "image.px"
                write_px(image_path, image)
                local = dict(spec)
                for name in ("skin", "face", "grey", "shown"):
                    array = local.get(name)
                    if isinstance(array, np.ndarray):
                        mask_path = root / f"{name}.px"
                        write_px(mask_path, np.ascontiguousarray(array))
                        local[name] = str(mask_path)
                request = root / "request.txt"
                write_request(request, image_path, local)
                try:
                    text = run_probe(args.probe, ["edit-auto-polish", mode, str(request), *blob])
                    phone = parse_probe(text)
                except Exception as exc:
                    diffs.append(f"{label}: probe failed ({exc}), op: {op}")
                    return
            if desk is None and phone is None:
                return
            compare_rows(diffs, label, desk, phone, op)
        except Exception as exc:
            diffs.append(f"{label}: case failed ({type(exc).__name__}: {exc}), op: {op}")

    grey = np.full((24, 32, 3), 140, np.uint8)
    bright = np.full((24, 32, 3), 230, np.uint8)
    bright[0:8, :, :] = 20
    white = np.full((16, 16, 3), 250, np.uint8)
    skin_u8 = np.zeros((16, 16, 3), np.uint8)
    skin_u8[..., 0] = 184
    skin_u8[..., 1] = 115
    skin_u8[..., 2] = 92
    mask = np.zeros((16, 16), np.uint8)
    mask[4:12, 4:12] = 1
    grey_mask = np.zeros((16, 16), np.uint8)
    shown = np.zeros((16, 16, 3), np.float32)
    shown[..., 0] = np.float32(0.72)
    shown[..., 1] = np.float32(0.45)
    shown[..., 2] = np.float32(0.36)
    cool = shown.copy()
    cool[..., 2] = np.float32(0.62)

    def work(arr, skin=None, face=None, bias=None, develop="", clipped=0.0):
        return WorkCopy(
            image=Image.fromarray(arr, "RGB"),
            face_mask=None if face is None else face.astype(bool),
            bias=dict(bias or {}),
            develop=develop,
            skin_mask=None if skin is None else skin.astype(bool),
            clipped=float(clipped),
        )

    def reading(scene="general", light="daylight", faces=0):
        return SceneReading(scene=scene, light=light, faces=faces)

    base_values = {"exposure": 0.0, "highlights": 0, "shadows": 0, "whites": 0, "blacks": 0, "contrast": 4, "vibrance": 2, "clarity": 1}

    polish_cases = [
        ("grey", grey, dict(base_values), "general", "daylight", 0, 0.0, {}, ""),
        ("portrait", bright, dict(base_values), "portrait", "daylight", 1, 0.0, {}, ""),
        ("stage", bright, {"contrast": 0, "vibrance": 10, "highlights": -5, "shadows": 0}, "night", "stage", 0, 0.0, {}, ""),
        ("sunset", grey, dict(base_values), "sunset", "daylight", 0, 0.0, {}, ""),
        ("lowkey", grey, dict(base_values), "lowKey", "night", 0, 0.02, {}, ""),
        ("white", white, dict(base_values), "general", "daylight", 0, 0.0, {}, ""),
        ("bias", grey, dict(base_values), "general", "daylight", 0, 0.0, {"exposure": 0.4}, ""),
        ("detail", grey, dict(base_values), "landscape", "daylight", 0, 0.0, {}, "detail=0,0,0,0,0,0"),
    ]
    for name, image, values, scene, light, faces, clipped, bias, develop in polish_cases:
        spec = {
            "values": values,
            "scene": scene,
            "light": light,
            "faces": faces,
            "clipped": clipped,
            "bias": bias,
            "develop": develop,
        }
        try:
            desk = as_items(_polish(work(image, bias=bias, develop=develop, clipped=clipped), dict(values), reading(scene, light, faces)))
        except Exception as exc:
            diffs.append(f"polish-{name}: desktop failed ({type(exc).__name__}: {exc}), op: _polish")
            continue
        run_case(f"polish-{name}", "polish", image, spec, desk, "_polish / cv2.blur")

    anchor = {"exposure": 1.25, "contrast": 10.0, "blacks": -8.0, "whites": 6.0, "vibrance": 4.0}
    finish_cases = [
        ("mix", {"exposure": 0.4, "contrast": 4, "vibrance": 12}, anchor, "normal"),
        ("low", {"exposure": 0.4, "contrast": 4, "vibrance": 12}, anchor, "low"),
        ("far", {"contrast": 40, "exposure": 0}, {"contrast": 0.0, "exposure": 20.0}, "normal"),
        ("half", {"exposure": 1.25, "contrast": 1}, {"exposure": 1.35, "contrast": 2.0}, "high"),
        ("tie", {"exposure": 0.05}, {"exposure": -0.05}, "normal"),
        ("new", {"contrast": 1}, {"exposure": 0.2, "blacks": 3.0}, "normal"),
        ("empty", {"contrast": 3}, {}, "normal"),
        ("none", {"contrast": 3}, None, "normal"),
        ("order", {"z": 1, "contrast": 5, "exposure": 1.0}, {"vibrance": 2.0, "exposure": 1.2, "contrast": 6.0}, "normal"),
        ("even-exp", {"exposure": 1.25}, {"exposure": 1.25}, "normal"),
        ("odd-exp", {"exposure": 1.35}, {"exposure": 1.35}, "normal"),
        ("even-int", {"contrast": 1}, {"contrast": 3.5}, "normal"),
        ("neg-half", {"blacks": 0}, {"blacks": -2.5}, "normal"),
    ]
    for name, values, anc, intent in finish_cases:
        spec = {"values": values, "anchor": anc, "intent": intent}
        desk = as_items(desktop_finish(values, anc, intent, _FINISH_BAND))
        run_case(f"finish-{name}", "finish", grey, spec, desk, "round")

    skin_cases = [
        ("no-mask", skin_u8, None, {}, {}, "daylight", None),
        ("patch", skin_u8, mask, {}, {}, "daylight", None),
        ("merge", skin_u8, mask, {}, {"orange": {"hue": 2, "saturation": -4, "luminance": 1}, "blue": {"hue": 0, "saturation": 8, "luminance": -10}}, "daylight", None),
        ("target", skin_u8, mask, {}, {}, "daylight", (44.0, 30.0)),
        ("target-far", skin_u8, mask, {}, {}, "daylight", (200.0, 30.0)),
        ("stage", skin_u8, mask, {}, {}, "stage", None),
        ("grey-face", np.full((16, 16, 3), 128, np.uint8), mask, {}, {}, "daylight", None),
    ]
    for name, image, skin_mask, values, hsl, light, target in skin_cases:
        spec = {"values": values, "hsl": hsl, "light": light, "faces": 1, "skin": skin_mask, "target": target}
        try:
            made = _skin(
                work(image, skin=skin_mask),
                dict(values),
                {band: dict(row) for band, row in hsl.items()},
                reading("portrait", light, 1),
                None if target is None else (float(target[0]), float(target[1])),
            )
            desk = [(band, int(row["hue"]), int(row["saturation"]), int(row["luminance"])) for band, row in made.items()]
        except Exception as exc:
            diffs.append(f"skin-{name}: desktop failed ({type(exc).__name__}: {exc}), op: _skin")
            continue
        run_case(f"skin-{name}", "skin", image, spec, desk, "_skin / cv2.cvtColor COLOR_RGB2Lab")

    stats_cases = [
        ("patch", skin_u8, mask, shown, False),
        ("cool", skin_u8, mask, cool, False),
        ("none", skin_u8, None, shown, False),
        ("render", skin_u8, mask, None, True),
    ]
    for name, image, skin_mask, rgb, render in stats_cases:
        spec = {"values": {}, "hsl": {}, "skin": skin_mask, "shown": "-" if rgb is None else rgb}
        if render:
            spec["shown"] = "-"
        try:
            made = _skin_stats(work(image, skin=skin_mask), {}, {}, None if rgb is None else rgb)
            if made is None:
                desk = None
            else:
                desk = [float(v) for v in made]
        except Exception as exc:
            diffs.append(f"stats-{name}: desktop failed ({type(exc).__name__}: {exc}), op: _skin_stats")
            continue
        # parse_probe returns a list for stats; compare_rows wants tuples. Wrap below.
        if desk is None:
            run_case(f"stats-{name}", "skin-stats", image, spec, None, "cv2.cvtColor COLOR_RGB2Lab")
        else:
            run_case(f"stats-{name}", "skin-stats", image, spec, [("L", desk[0]), ("C", desk[1]), ("H", desk[2])], "cv2.cvtColor COLOR_RGB2Lab")

    return print_total(diffs)


if __name__ == "__main__":
    raise SystemExit(main())
