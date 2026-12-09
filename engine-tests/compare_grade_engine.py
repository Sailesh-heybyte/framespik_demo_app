"""Compare desktop grade._engine_develop and its stages with the edit-grade_engine probe.

Float arguments are little-endian float64 hex, the same bytes as struct.pack('<d', value).
Images are .px files. Stages that only use NumPy are bit-exact float32. Stages that call
cv2.GaussianBlur or cv2.remap use the uint8 pixel rule (np.rint of the float image times 255).
"""

from __future__ import annotations

import struct
import tempfile
import types
from pathlib import Path

import numpy as np

from edit_compare_common import (
    check_f32,
    check_f64,
    check_pixels,
    iter_photos,
    make_parser,
    print_total,
    read_px,
    require_probe,
    run_probe,
    setup_desktop,
    write_px,
)

AMOUNT_KEYS = (
    "warmth",
    "tint",
    "exposure",
    "contrast",
    "highlights",
    "shadows",
    "whites",
    "blacks",
    "fade",
    "texture",
    "clarity",
    "dehaze",
    "highlightTone",
    "shadowTone",
    "vibrance",
    "saturation",
)


def f64hex(value) -> str:
    return struct.pack("<d", float(value)).hex()


def tokens(*values) -> list[str]:
    out = []
    for value in values:
        out.append(value if isinstance(value, str) else f64hex(value))
    return out


def as_u8(image: np.ndarray) -> np.ndarray:
    """grade.py's output quantiser: nan_to_num, then rint(x * 255)."""
    finished = np.nan_to_num(np.asarray(image, dtype=np.float32), nan=0.0, posinf=1.0, neginf=0.0)
    return np.clip(np.rint(finished * 255.0), 0, 255).astype(np.uint8)


def picture(height: int, width: int, wild: bool = False) -> np.ndarray:
    yy, xx = np.mgrid[0:height, 0:width]
    span = max(width + height - 2, 1)
    rgb = np.stack(
        [
            (xx / max(width - 1, 1)).astype(np.float32),
            (yy / max(height - 1, 1)).astype(np.float32),
            ((xx + yy) / span).astype(np.float32),
        ],
        axis=-1,
    ).astype(np.float32)
    if wild:
        rgb = rgb.copy()
        rgb[0, 0] = (-0.25, 0.04045, 1.3)
        rgb[0, min(1, width - 1)] = (0.0031308, 0.0, 0.5)
        rgb[-1, -1] = (1.0, 1.0, 1.0)
    return np.ascontiguousarray(rgb, dtype=np.float32)


def ramp(count: int, low: float, high: float) -> np.ndarray:
    return np.linspace(low, high, count, dtype=np.float32).reshape(1, count)


def full_amount(updates: dict | None = None) -> dict:
    amount = {key: 0.0 for key in AMOUNT_KEYS}
    if updates:
        amount.update(updates)
    return amount


def blank_extra() -> dict:
    return {"tables": {}, "mixer": {}, "wheels": None}


def tinted_lut(size: int = 2, bias=(0.08, 0.0, 0.02)) -> tuple[object, np.ndarray]:
    from photoCulling.services.cullGrade.editing.adobe_tables import BakedLut

    tiles = np.zeros((size, size * size, 3), np.float32)
    shift = np.array(bias, np.float32)
    for blue in range(size):
        for green in range(size):
            for red in range(size):
                base = np.array([red, green, blue], np.float32) / np.float32(size - 1)
                tiles[green, blue * size + red] = np.clip(base * np.float32(0.85) + shift, 0, 1)
    tiles = np.ascontiguousarray(tiles, dtype=np.float32)
    return BakedLut(size=size, tiles=tiles), tiles


def write_request(path: Path, tmp: Path, amount, scale, mono, extra, spec, tables, cal, hsl, layer) -> None:
    lines = [f"scale {f64hex(scale)}", f"mono {1 if mono else 0}"]
    for key in AMOUNT_KEYS:
        lines.append(f"amount {key} {f64hex(amount[key])}")
    if hsl:
        for color, row in hsl.items():
            lines.append("hsl " + " ".join([color, *tokens(*row)]))
    mixer = (extra or {}).get("mixer") or {}
    for band, value in mixer.items():
        lines.append(f"mixer {band} {f64hex(value)}")
    if spec and spec.get("mono") is not None:
        lines.append("spec-mono " + " ".join(tokens(*spec["mono"])))
    if cal is not None:
        lines.append("cal " + " ".join(tokens(*cal)))
    wheels = (extra or {}).get("wheels")
    if wheels:
        lines.append(f"extra-blend {f64hex(wheels.get('blend', 50))}")
        lines.append(f"extra-balance {f64hex(wheels.get('balance', 0))}")
        for name, row in (wheels.get("regions") or {}).items():
            lines.append("extra-wheel " + " ".join([name, *tokens(*row)]))
    spec_wheels = (spec or {}).get("wheels")
    if spec_wheels:
        lines.append(f"spec-blend {f64hex(spec_wheels.get('blend', 50))}")
        lines.append(f"spec-balance {f64hex(spec_wheels.get('balance', 0))}")
        for name, row in (spec_wheels.get("regions") or {}).items():
            lines.append("spec-wheel " + " ".join([name, *tokens(*row)]))
    for label, group in (("extra-table", (extra or {}).get("tables") or {}), ("table", tables or {})):
        for channel, values in group.items():
            file = tmp / f"{label}-{channel}.px"
            write_px(file, np.ascontiguousarray(values, dtype=np.float32).reshape(1, -1))
            lines.append(f"{label} {channel} {file}")
    if layer is not None and layer.look_lut is not None:
        file = tmp / "look.px"
        write_px(file, layer.look_lut.tiles)
        lines.append(f"look {layer.look_lut.size} {file}")
    if layer is not None and layer.rgb_lut is not None:
        file = tmp / "rgb.px"
        write_px(file, layer.rgb_lut.tiles)
        lines.append(f"rgb {layer.rgb_lut.size} {file}")
    path.write_text("\n".join(lines) + "\n", encoding="ascii")


def compare_stage(diffs, probe, tmp, name, image, desk, arguments, *, pixels=False, op=""):
    stem = tmp / name.replace(" ", "-")
    src = Path(str(stem) + "-in.px")
    dst = Path(str(stem) + "-out.px")
    write_px(src, image)
    run_probe(probe, ["edit-grade_engine", "stage", name, str(src), str(dst), *arguments])
    phone = read_px(dst)
    if pixels:
        check_pixels(diffs, name, as_u8(desk), as_u8(phone), op)
    else:
        check_f32(diffs, name, desk, phone)


def compare_develop(diffs, probe, tmp, name, image, grade, amount, *, layer=None, extra=None, spec=None,
                    tables=None, cal=None, hsl=None, mono=False, scale=1.0, pixels=False, op=""):
    extra = blank_extra() if extra is None else extra
    spec = {} if spec is None else spec
    tables = {} if tables is None else tables
    folder = tmp / name
    folder.mkdir(parents=True, exist_ok=True)
    src = folder / "in.px"
    dst = folder / "out.px"
    write_px(src, image)
    write_request(folder / "request.txt", folder, amount, scale, mono, extra, spec, tables, cal, hsl, layer)
    run_probe(probe, ["edit-grade_engine", "develop", str(src), str(dst), str(folder / "request.txt")])
    phone = read_px(dst)
    desk = grade._engine_develop(image, amount, layer, extra, spec, tables, cal, hsl, mono, scale)
    if pixels:
        check_pixels(diffs, name, as_u8(desk), as_u8(phone), op)
    else:
        check_f32(diffs, name, desk, phone)


def both_raise(diffs, name, desktop, probe_call) -> None:
    desk_raised = False
    try:
        desktop()
    except Exception:
        desk_raised = True
    probe_raised = False
    try:
        probe_call()
    except RuntimeError:
        probe_raised = True
    if desk_raised and probe_raised:
        return
    diffs.append(f"{name}: desktop raised {desk_raised}, probe raised {probe_raised}")


def main() -> int:
    parser = make_parser("Compare grade._engine_develop with the edit-grade_engine probe.")
    args = parser.parse_args()
    missing = require_probe(args.probe)
    if missing is not None:
        return missing
    setup_desktop(args.desktop)
    from photoCulling.services.cullGrade.editing import grade

    diffs: list[str] = []
    base = picture(6, 8, wild=True)
    wide = picture(32, 24)
    with tempfile.TemporaryDirectory(prefix="grade_engine_") as folder:
        tmp = Path(folder)
        compare_stage(diffs, args.probe, tmp, "luma", base, grade._luma(base), [])
        compare_stage(diffs, args.probe, tmp, "to-linear", base, grade._to_linear(base), [])
        linear = grade._to_linear(base)
        compare_stage(diffs, args.probe, tmp, "to-srgb", linear, grade._to_srgb(linear), [])
        compare_stage(diffs, args.probe, tmp, "balance", linear, grade._balance(linear, 0.35, -0.2), tokens(0.35, -0.2))
        compare_stage(diffs, args.probe, tmp, "balance-off", linear, grade._balance(linear, 0.0, 0.0), tokens(0.0, 0.0))
        compare_stage(diffs, args.probe, tmp, "exposure", linear, grade._exposure(linear, 0.2), tokens(0.2))
        compare_stage(diffs, args.probe, tmp, "exposure-down", linear, grade._exposure(linear, -0.4), tokens(-0.4))
        compare_stage(diffs, args.probe, tmp, "exposure-off", linear, grade._exposure(linear, 0.0), tokens(0.0))
        values = ramp(16, 0.0, 1.0)
        compare_stage(diffs, args.probe, tmp, "smoothstep", values, grade._smoothstep(0.35, 0.95, values), tokens(0.35, 0.95))
        tone_args = (0.4, -0.3, 0.5, 0.2, -0.15)
        compare_stage(
            diffs, args.probe, tmp, "tone", wide, grade._tone(grade._to_linear(wide), *tone_args), tokens(*tone_args),
            pixels=True, op="cv2.GaussianBlur",
        )
        flat = grade._tone(linear, 0, 0, 0, 0, 0)
        compare_stage(diffs, args.probe, tmp, "tone-off", linear, flat, tokens(0, 0, 0, 0, 0))
        compare_stage(diffs, args.probe, tmp, "tone-flat", linear, grade._tone(linear, -0.5, 0, 0, 0, 0), tokens(-0.5, 0, 0, 0, 0))
        compare_stage(diffs, args.probe, tmp, "fade", base, grade._fade(base, 0.4), tokens(0.4))
        compare_stage(diffs, args.probe, tmp, "fade-off", base, grade._fade(base, 0.0), tokens(0.0))
        compare_stage(diffs, args.probe, tmp, "colour", base, grade._colour(base, 0.6, -0.25), tokens(0.6, -0.25))
        compare_stage(diffs, args.probe, tmp, "dehaze", base, grade._dehaze(base, -0.35), tokens(-0.35))
        compare_stage(diffs, args.probe, tmp, "split-tone", base, grade._split_tone(base, 0.4, -0.3), tokens(0.4, -0.3))
        compare_stage(
            diffs, args.probe, tmp, "texture", wide, grade._texture(wide, 0.7), tokens(0.7),
            pixels=True, op="cv2.GaussianBlur",
        )
        compare_stage(
            diffs, args.probe, tmp, "clarity", wide, grade._clarity(wide, -0.4), tokens(-0.4),
            pixels=True, op="cv2.GaussianBlur",
        )
        big = picture(250, 250)
        compare_stage(
            diffs, args.probe, tmp, "clarity-radius", big, grade._clarity(big, 0.5), tokens(0.5),
            pixels=True, op="cv2.GaussianBlur",
        )
        hues = ramp(12, -20.0, 400.0)
        compare_stage(diffs, args.probe, tmp, "band-weight", hues, grade._band_weight(hues, 30.0), tokens(30.0))
        hue, sat, val = grade._to_hsv(base)
        stacked = np.stack([hue, sat, val], axis=-1).astype(np.float32)
        compare_stage(diffs, args.probe, tmp, "to-hsv", base, stacked, [])
        compare_stage(diffs, args.probe, tmp, "from-hsv", stacked, grade._from_hsv(hue, sat, val), [])
        mixer = [20.0, 0.0, -15.0, 0.0, 0.0, 40.0, 0.0, -5.0]
        compare_stage(
            diffs, args.probe, tmp, "monochrome", base, grade._monochrome(base, mixer, 0.8), tokens(0.8, *mixer),
        )
        rows = {"orange": (15.0, -20.0, 10.0), "blue": (-30.0, 40.0, -5.0)}
        hsl_args = tokens(1.0)
        for color, row in rows.items():
            hsl_args += tokens(color, *row)
        compare_stage(diffs, args.probe, tmp, "hsl", base, grade._hsl(base, rows, 1.0), hsl_args)
        wheel = {
            "regions": {"shadows": (220.0, 40.0, -10.0), "highlights": (40.0, 25.0, 5.0)},
            "blend": 30.0,
            "balance": -20.0,
        }
        wheel_args = tokens(0.75, 30.0, -20.0)
        for name, row in wheel["regions"].items():
            wheel_args += tokens(name, *row)
        compare_stage(diffs, args.probe, tmp, "wheels", base, grade._wheels(base, wheel, 0.75), wheel_args)
        cal = [10.0, -15.0, 20.0, 0.0, -10.0, 5.0, 30.0]
        compare_stage(diffs, args.probe, tmp, "calibration", base, grade._calibration(base, cal, 0.6), tokens(0.6, *cal))

        for hue_value in (0.0, 30.0, 359.9, -10.0, 360.0):
            desk = grade._pure(hue_value)
            text = run_probe(args.probe, ["edit-grade_engine", "pure", f64hex(hue_value)]).strip()
            check_f32(diffs, f"pure-{hue_value}", desk, text)

        mixer_cases = [
            ("none", None, {}),
            ("empty", [], {}),
            ("bands", [10.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, -20.0], {"red": 5.0, "blue": -3.0}),
            ("clamp", [90.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0], {"red": 50.0}),
        ]
        for label, own, profile in mixer_cases:
            desk = np.array(grade._merged_mixer(own, profile), dtype=np.float64)
            command = ["edit-grade_engine", "merged-mixer"]
            if own is None:
                command.append("none")
            elif len(own) == 0:
                command.append("empty")
            else:
                command += ["values", str(len(own)), *tokens(*own)]
            for band, value in profile.items():
                command += [band, f64hex(value)]
            text = run_probe(args.probe, command)
            phone = np.frombuffer(bytes.fromhex(text.strip()), dtype="<f8")
            check_f64(diffs, f"merged-mixer-{label}", desk, phone)

        both_raise(
            diffs,
            "merged-mixer-short",
            lambda: grade._merged_mixer([1.0, 2.0, 3.0], {}),
            lambda: run_probe(args.probe, ["edit-grade_engine", "merged-mixer", "values", "3", *tokens(1.0, 2.0, 3.0)]),
        )

        def boom(_rgb):
            raise RuntimeError("stage")

        def bad_shape(_rgb):
            return np.zeros((1, 1, 3), np.float32)

        src = tmp / "guard-in.px"
        thrown = tmp / "guard-throw.px"
        shaped = tmp / "guard-shape.px"
        write_px(src, base)
        run_probe(args.probe, ["edit-grade_engine", "guard-throw", str(src), str(thrown)])
        run_probe(args.probe, ["edit-grade_engine", "guard-shape", str(src), str(shaped)])
        check_f32(diffs, "guard-throw", grade._guard(boom, base), read_px(thrown))
        check_f32(diffs, "guard-shape", grade._guard(bad_shape, base), read_px(shaped))

        stopped = False
        try:
            with grade.stop_when(lambda: True):
                grade._guard(lambda rgb: rgb, base)
        except grade.RenderStopped:
            stopped = True
        if not stopped:
            diffs.append("guard-stop: desktop did not raise RenderStopped")
        try:
            run_probe(args.probe, ["edit-grade_engine", "guard-stop"])
            diffs.append("guard-stop: probe did not raise RenderStopped")
        except RuntimeError as exc:
            if "RenderStopped" not in str(exc):
                diffs.append(f"guard-stop: probe error {exc}")

        amount = full_amount({"exposure": 0.2, "contrast": 0.35, "vibrance": 0.4, "saturation": -0.2})
        tiny = np.zeros((2, 2, 3), np.float32)
        tiny[0, 0] = (0.2, 0.4, 0.6)
        tiny[0, 1] = (1, 0, 0)
        tiny[1, 0] = (0.04, 0.5, 0.9)
        tiny[1, 1] = (0.8, 0.8, 0.2)
        compare_develop(diffs, args.probe, tmp, "develop-basic", tiny, grade, amount)
        compare_develop(diffs, args.probe, tmp, "develop-zero", base, grade, full_amount())
        compare_develop(
            diffs, args.probe, tmp, "develop-sliders", base, grade,
            full_amount({
                "warmth": 0.15, "tint": -0.1, "exposure": -0.25, "contrast": -0.3,
                "whites": 0.2, "blacks": -0.1, "fade": 0.2, "dehaze": 0.35,
                "highlightTone": 0.4, "shadowTone": -0.2, "vibrance": 0.3, "saturation": 0.15,
            }),
        )
        compare_develop(
            diffs, args.probe, tmp, "develop-blur", wide, grade,
            full_amount({"highlights": -0.4, "shadows": 0.35, "texture": 0.5, "clarity": 0.25}),
            pixels=True, op="cv2.GaussianBlur",
        )
        compare_develop(
            diffs, args.probe, tmp, "develop-hsl", base, grade, full_amount({"saturation": 0.1}),
            hsl={"red": (20.0, 0.0, -10.0), "green": (0.0, 30.0, 0.0), "magenta": (-10.0, 0.0, 15.0)},
            scale=0.5,
        )
        compare_develop(
            diffs, args.probe, tmp, "develop-wheels", base, grade, full_amount(),
            extra={
                "tables": {},
                "mixer": {},
                "wheels": {"regions": {"shadows": (200.0, 35.0, 0.0), "midtones": (40.0, 0.0, 20.0)}, "blend": 40.0, "balance": 15.0},
            },
            spec={"wheels": {"regions": {"global": (15.0, 10.0, -5.0)}, "blend": 70.0, "balance": -10.0}},
            scale=0.9,
        )
        compare_develop(
            diffs, args.probe, tmp, "develop-mono", base, grade, full_amount({"exposure": 0.1}),
            extra={"tables": {}, "mixer": {"red": 8.0, "blue": -4.0}, "wheels": None},
            spec={"mono": [20.0, 0.0, -10.0, 0.0, 0.0, 30.0, 0.0, 5.0]},
            mono=True, scale=0.7,
        )
        compare_develop(
            diffs, args.probe, tmp, "develop-cal", base, grade, full_amount(),
            cal=[5.0, 12.0, -20.0, -8.0, 15.0, 0.0, -25.0], scale=0.85,
        )
        compare_develop(
            diffs, args.probe, tmp, "develop-bad-cal", base, grade, full_amount({"exposure": 0.15}),
            cal=[1.0, 2.0, 3.0],
        )
        compare_develop(
            diffs, args.probe, tmp, "develop-bad-hsl", base, grade, full_amount({"fade": 0.1}),
            hsl={"nope": (1.0, 2.0, 3.0), "red": (10.0, 0.0, 0.0)},
        )
        desk_raised = False
        try:
            grade._engine_develop(
                base, full_amount(), None, blank_extra(), {"mono": [1.0, 2.0, 3.0]}, {}, None, None, True, 1.0,
            )
        except Exception:
            desk_raised = True
        probe_raised = False
        try:
            short = tmp / "develop-short-mono"
            short.mkdir(parents=True, exist_ok=True)
            write_px(short / "in.px", base)
            write_request(
                short / "request.txt", short, full_amount(), 1.0, True, blank_extra(),
                {"mono": [1.0, 2.0, 3.0]}, {}, None, None, None,
            )
            run_probe(
                args.probe,
                ["edit-grade_engine", "develop", str(short / "in.px"), str(short / "out.px"), str(short / "request.txt")],
            )
        except RuntimeError:
            probe_raised = True
        if not (desk_raised and probe_raised):
            diffs.append(f"develop-short-mono: desktop raised {desk_raised}, probe raised {probe_raised}")
        luma_table = np.array([0.0, 0.02, 0.15, 0.4, 0.7, 0.9, 0.98, 1.0], np.float32)
        red_table = np.array([0.0, 0.2, 0.55, 0.8, 1.0], np.float32)
        compare_develop(
            diffs, args.probe, tmp, "develop-curves", base, grade, full_amount({"contrast": 0.2}),
            extra={"tables": {"luma": luma_table}, "mixer": {}, "wheels": None},
            tables={"red": red_table},
        )
        look, _look_tiles = tinted_lut(2, (0.08, 0.0, 0.02))
        rgb_lut, _rgb_tiles = tinted_lut(2, (0.0, 0.05, 0.1))
        compare_develop(
            diffs, args.probe, tmp, "develop-look", base, grade, full_amount({"exposure": 0.1}),
            layer=types.SimpleNamespace(look_lut=look, rgb_lut=None),
            pixels=True, op="cv2.remap",
        )
        compare_develop(
            diffs, args.probe, tmp, "develop-rgb", base, grade, full_amount(),
            layer=types.SimpleNamespace(look_lut=None, rgb_lut=rgb_lut),
            pixels=True, op="cv2.remap",
        )
        compare_develop(
            diffs, args.probe, tmp, "develop-both-luts", base, grade, full_amount({"exposure": 0.05}),
            layer=types.SimpleNamespace(look_lut=look, rgb_lut=rgb_lut),
            pixels=True, op="cv2.remap",
        )

        if args.photos:
            from PIL import Image

            for path in list(iter_photos(args.photos))[:2]:
                photo = np.asarray(Image.open(path).convert("RGB"), dtype=np.float32) / 255.0
                photo = np.ascontiguousarray(photo)
                if photo.shape[0] * photo.shape[1] > 1_500_000:
                    print(f"skipped large photo {path.name}")
                    continue
                tag = path.stem
                compare_develop(
                    diffs, args.probe, tmp, f"photo-{tag}-exact", photo, grade,
                    full_amount({"exposure": 0.15, "contrast": 0.2, "vibrance": 0.25, "warmth": 0.05}),
                )
                compare_develop(
                    diffs, args.probe, tmp, f"photo-{tag}-blur", photo, grade,
                    full_amount({"highlights": 0.3, "clarity": 0.4}),
                    pixels=True, op="cv2.GaussianBlur",
                )

    return print_total(diffs)


if __name__ == "__main__":
    raise SystemExit(main())
