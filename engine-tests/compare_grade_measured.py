"""Desktop `_measured_develop` against `fpk_probe edit-grade_measured`.

The picture this function returns is float32. The pixel rule is applied after the
same quantisation `apply_grade` uses (`nan_to_num`, then `np.rint(x * 255)`).
Float stages inside the function are named as the op `measuredDevelop`.

Host build of the probe is NOT RUN here. This script is what the integrator runs.
"""

from __future__ import annotations

import json
import sys
import tempfile
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent))

from edit_compare_common import (  # noqa: E402
    check_pixels,
    le_hex,
    make_parser,
    print_total,
    read_px,
    require_probe,
    run_probe,
    setup_desktop,
    write_px,
)

CONTROLS = (
    "warmth",
    "tint",
    "exposure",
    "contrast",
    "clarity",
    "vibrance",
    "saturation",
    "highlightTone",
    "shadowTone",
    "highlights",
    "shadows",
    "whites",
    "blacks",
    "texture",
    "dehaze",
    "vignette",
    "fade",
    "grain",
)

OP = "measuredDevelop"


def f64hex(value) -> str:
    import struct

    return struct.pack("<d", float(value)).hex()


def f32hex(array) -> str:
    return le_hex(array, np.float32)


def amounts(**over) -> dict:
    values = {name: 0.0 for name in CONTROLS}
    values.update(over)
    return values


def quantize(rgb: np.ndarray) -> np.ndarray:
    """grade.py:184, the uint8 the pixel rule is defined on."""
    finished = np.nan_to_num(np.asarray(rgb, dtype=np.float32), nan=0.0, posinf=1.0, neginf=0.0)
    return np.clip(np.rint(finished * 255.0), 0, 255).astype(np.uint8)


def gradient() -> np.ndarray:
    height, width = 6, 8
    rgb = np.zeros((height, width, 3), dtype=np.float32)
    for y in range(height):
        for x in range(width):
            rgb[y, x, 0] = np.float32(x / (width - 1))
            rgb[y, x, 1] = np.float32(y / (height - 1))
            rgb[y, x, 2] = np.float32(0.2 + 0.6 * ((x + y) % 5) / 4.0)
    return rgb


def outside() -> np.ndarray:
    """Values outside 0..1, so `_to_linear` is not the clipped sRGB decode."""
    return np.array(
        [[[-0.2, 0.0, 1.4], [0.04, 0.05, 0.9]], [[0.2, 0.8, 0.1], [1.0, 1.0, 1.0]]],
        dtype=np.float32,
    )


def shifted_lut(size: int, channel: int, shift: float):
    from photoCulling.services.cullGrade.editing.adobe_tables import BakedLut

    ramp = np.linspace(0.0, 1.0, size, dtype=np.float32)
    red, green, blue = np.meshgrid(ramp, ramp, ramp, indexing="ij")
    planes = [red, green, blue]
    planes[channel] = np.clip(planes[channel] + np.float32(shift), 0.0, 1.0).astype(np.float32)
    mapped = np.stack(planes, axis=-1)
    tiles = np.ascontiguousarray(mapped.transpose(1, 2, 0, 3).reshape(size, size * size, 3), dtype=np.float32)
    return BakedLut(size=size, tiles=tiles)


def measured(key=None, parametric=False, light=None, tone=None, colour=None, finish=None) -> dict:
    return {
        "light": light,
        "tone": tone,
        "colour": colour,
        "finish": finish,
        "parametric": parametric,
        "key": key,
    }


def extra(tables=None, mixer=None, wheels=None) -> dict:
    return {"tables": {} if tables is None else tables, "mixer": {} if mixer is None else mixer, "wheels": wheels}


def wheel_rows(rows, blend, balance) -> dict:
    return {
        "regions": {name: (hue, sat, lum) for name, hue, sat, lum in rows},
        "blend": float(blend),
        "balance": float(balance),
    }


def build_cases(profile_tables: dict) -> list[dict]:
    from photoCulling.services.cullGrade.editing.edit_profiles import ProfileLayer

    red = shifted_lut(4, 0, 0.08)
    blue = shifted_lut(4, 2, -0.12)
    lift = {"luma": [(0.0, 0.0), (0.5, 0.7), (1.0, 1.0)]}
    para = [20, -10, 0, 15, 20, 50, 80]
    return [
        {
            "name": "zero",
            "amount": amounts(),
            "measured": measured(),
            "layer": None,
            "extra": extra(),
            "spec": {},
            "curves": {},
            "mono": False,
            "scale": 1.0,
        },
        {
            "name": "sliders",
            "amount": amounts(dehaze=0.35, highlights=-0.4, shadows=0.55, texture=0.2, clarity=-0.15, exposure=0.1, contrast=0.25, blacks=-0.2),
            "measured": measured(key=-1.25),
            "layer": None,
            "extra": extra(),
            "spec": {},
            "curves": {},
            "mono": False,
            "scale": 1.0,
        },
        {
            "name": "vignette-crop",
            "amount": amounts(vignette=-0.3, exposure=0.05),
            "measured": measured(),
            "layer": None,
            "extra": extra(),
            "spec": {"fx": [40, 10, 60, 5, 25, 50], "crop": [100, 80, 900, 920, 0]},
            "curves": {},
            "mono": False,
            "scale": 0.8,
        },
        {
            "name": "vignette-default",
            "amount": amounts(vignette=0.45),
            "measured": measured(),
            "layer": None,
            "extra": extra(),
            "spec": {},
            "curves": {},
            "mono": False,
            "scale": 1.0,
        },
        {
            "name": "whites-rebuild",
            "amount": amounts(whites=0.5, dehaze=0.2, highlights=-1.0, exposure=0.4, contrast=0.3, shadows=0.1),
            "measured": measured(key=-1.5),
            "layer": None,
            "extra": extra(),
            "spec": {"para": para},
            "curves": {},
            "mono": False,
            "scale": 1.0,
        },
        {
            "name": "fade-split",
            "amount": amounts(fade=0.4, highlightTone=0.7, shadowTone=-0.5),
            "measured": measured(),
            "layer": None,
            "extra": extra(),
            "spec": {},
            "curves": {},
            "mono": False,
            "scale": 1.0,
        },
        {
            "name": "fade-negative",
            "amount": amounts(fade=-0.2, texture=0.25),
            "measured": measured(),
            "layer": None,
            "extra": extra(),
            "spec": {},
            "curves": {},
            "mono": False,
            "scale": 1.0,
        },
        {
            "name": "mono",
            "amount": amounts(contrast=0.1),
            "measured": measured(),
            "layer": None,
            "extra": extra(mixer={"red": 15.0, "blue": -10.0}),
            "spec": {"mono": [0, 20, 0, -5, 0, 10, 0, -20]},
            "curves": {},
            "mono": True,
            "scale": 0.6,
        },
        {
            "name": "wheels",
            "amount": amounts(),
            "measured": measured(),
            "layer": None,
            "extra": extra(wheels=wheel_rows([("shadows", 220.0, 40.0, -10.0), ("global", 40.0, 15.0, 5.0)], 35, -20)),
            "spec": {},
            "curves": {},
            "mono": False,
            "scale": 1.0,
        },
        {
            "name": "finish-skips-curves",
            "amount": amounts(contrast=0.2),
            "measured": measured(finish=blue),
            "layer": None,
            "extra": extra(),
            "spec": {"para": para},
            "curves": lift,
            "mono": False,
            "scale": 1.0,
        },
        {
            "name": "point-curves",
            "amount": amounts(),
            "measured": measured(colour=red),
            "layer": None,
            "extra": extra(),
            "spec": {"para": para},
            "curves": lift,
            "mono": False,
            "scale": 1.0,
        },
        {
            "name": "parametric-skips-para",
            "amount": amounts(contrast=0.15),
            "measured": measured(parametric=True, colour=blue),
            "layer": None,
            "extra": extra(),
            "spec": {"para": para},
            "curves": lift,
            "mono": False,
            "scale": 1.0,
        },
        {
            "name": "look-rgb",
            "amount": amounts(dehaze=0.1),
            "measured": measured(),
            "layer": ProfileLayer(look_lut=red, rgb_lut=blue),
            "extra": extra(),
            "spec": {},
            "curves": {},
            "mono": False,
            "scale": 1.0,
        },
        {
            "name": "profile-tables",
            "amount": amounts(fade=0.15),
            "measured": measured(),
            "layer": None,
            "extra": extra(tables=profile_tables),
            "spec": {},
            "curves": {},
            "mono": False,
            "scale": 1.0,
        },
        {
            "name": "scale-zero",
            "amount": amounts(),
            "measured": measured(),
            "layer": None,
            "extra": extra(wheels=wheel_rows([("midtones", 10.0, 80.0, 0.0)], 50, 0)),
            "spec": {"mono": [10, 0, 0, 0, 0, 0, 0, 0]},
            "curves": {},
            "mono": True,
            "scale": 0.0,
        },
    ]


def case_json(folder: Path, case: dict) -> None:
    layer = case["layer"]
    wheels = case["extra"]["wheels"]
    spec = case["spec"]
    payload = {
        "scale": f64hex(case["scale"]),
        "mono": bool(case["mono"]),
        "parametric": bool(case["measured"]["parametric"]),
        "key": None if case["measured"]["key"] is None else f64hex(case["measured"]["key"]),
        "amount": {name: f64hex(value) for name, value in case["amount"].items()},
        "light": lut_file(folder, "light", case["measured"]["light"]),
        "tone": lut_file(folder, "tone", case["measured"]["tone"]),
        "colour": lut_file(folder, "colour", case["measured"]["colour"]),
        "finish": lut_file(folder, "finish", case["measured"]["finish"]),
        "look": lut_file(folder, "look", None if layer is None else layer.look_lut),
        "rgb": lut_file(folder, "rgb", None if layer is None else layer.rgb_lut),
        "curves": {
            channel: [[f64hex(x), f64hex(y)] for x, y in points] for channel, points in case["curves"].items()
        },
        "spec": {
            "fx": spec.get("fx"),
            "crop": spec.get("crop"),
            "para": spec.get("para"),
            "mono": spec.get("mono"),
        },
        "extra": {
            "tables": {name: f32hex(table) for name, table in case["extra"]["tables"].items()},
            "mixer": {name: f64hex(value) for name, value in case["extra"]["mixer"].items()},
            "wheels": None
            if wheels is None
            else {
                "blend": f64hex(wheels["blend"]),
                "balance": f64hex(wheels["balance"]),
                "regions": [[name, f64hex(row[0]), f64hex(row[1]), f64hex(row[2])] for name, row in wheels["regions"].items()],
            },
        },
    }
    (folder / "case.json").write_text(json.dumps(payload), encoding="utf-8")


def lut_file(folder: Path, name: str, lut):
    if lut is None:
        return None
    rel = f"{name}.px"
    write_px(folder / rel, np.asarray(lut.tiles, dtype=np.float32))
    return rel


def run_one(probe, folder: Path, name: str, rgb: np.ndarray, case: dict, diffs: list[str], measured_develop) -> None:
    folder.mkdir(parents=True)
    pristine = np.ascontiguousarray(rgb, dtype=np.float32)
    write_px(folder / "in.px", pristine)
    case_json(folder, case)
    try:
        desk = measured_develop(
            pristine.copy(),
            case["amount"],
            case["measured"],
            case["layer"],
            case["extra"],
            case["spec"],
            case["curves"],
            case["mono"],
            case["scale"],
        )
    except Exception as err:  # noqa: BLE001 - the compare must still print a total
        diffs.append(f"{name}: desktop {type(err).__name__}: {err}, op: {OP}")
        return
    desk = np.asarray(desk)
    if desk.dtype != np.float32 or desk.ndim != 3 or desk.shape[2] != 3:
        diffs.append(f"{name}: desktop returned {desk.dtype} {desk.shape}, op: {OP}")
        return
    try:
        run_probe(
            probe,
            ["edit-grade_measured", str(folder / "in.px"), str(folder / "case.json"), str(folder / "out.px")],
        )
    except RuntimeError as err:
        diffs.append(f"{name}: probe {err}, op: {OP}")
        return
    phone = read_px(folder / "out.px")
    if phone.dtype != np.float32:
        diffs.append(f"{name}: probe dtype {phone.dtype}, op: {OP}")
        return
    check_pixels(diffs, name, quantize(desk), quantize(phone), OP)


def main() -> int:
    parser = make_parser("Compare grade.py _measured_develop with edit-grade_measured.")
    args = parser.parse_args()
    missing = require_probe(args.probe)
    if missing is not None:
        return missing
    setup_desktop(args.desktop)
    try:
        from photoCulling.services.cullGrade.editing.curves import curve_tables
        from photoCulling.services.cullGrade.editing.grade import _measured_develop
    except Exception as err:  # noqa: BLE001
        print("TOTAL differences: NOT RUN")
        print(f"op: desktop import failed ({err})")
        return 2

    profile_tables = curve_tables({"luma": [(0.0, 0.0), (0.25, 0.4), (1.0, 1.0)]}, None)
    cases = build_cases(profile_tables)
    images = {"gradient": gradient(), "outside": outside()}
    if args.photos:
        from PIL import Image

        from edit_compare_common import iter_photos

        for photo in iter_photos(args.photos):
            image = Image.open(photo).convert("RGB")
            image.thumbnail((48, 48))
            images[photo.stem] = np.asarray(image, dtype=np.float32) / 255.0

    diffs: list[str] = []
    photo_names = {"zero", "sliders", "vignette-crop", "fade-split"}
    with tempfile.TemporaryDirectory(prefix="grade_measured_") as temp:
        root = Path(temp)
        for image_name, rgb in images.items():
            for case in cases:
                wanted = case.get("image")
                if wanted and wanted != image_name:
                    continue
                if image_name not in ("gradient", "outside") and case["name"] not in photo_names:
                    continue
                if not wanted and image_name == "outside" and case["name"] != "look-rgb":
                    # The out-of-range picture is only the look/rgb case. Other cases use the gradient.
                    continue
                run_one(args.probe, root / f"{image_name}-{case['name']}", f"{image_name}-{case['name']}", rgb, case, diffs, _measured_develop)
    return print_total(diffs)


if __name__ == "__main__":
    sys.exit(main())
