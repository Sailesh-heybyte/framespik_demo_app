"""Desktop vs probe for lc_render.py from _apply_lut through render_display.

    python engine-tests/compare_lc_render_b.py --desktop <desktop v5.0.3>/resources/django --probe <fpk_probe>

Float32 tables (luma, gamut, grain, calibration) are bit-exact. Slider results are
float64 (1e-12 relative). Image planes that go through log2, exp, sqrt, smooth,
oklab, or curves use np.rint(x * float32(255)) codes: 0, or ±1 on < 0.1% of
samples with the op named. A difference of 2 or more fails.
"""

from __future__ import annotations

import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

import numpy as np

from edit_compare_common import (
    PIXEL_FRACTION,
    check_f32,
    check_f64,
    make_parser,
    print_total,
    read_px,
    require_probe,
    run_probe,
    setup_desktop,
    write_px,
)

COMMAND = "edit-lc_render_b"


def fmt(value) -> str:
    return format(float(value), ".17g")


def scene(height: int = 6, width: int = 8) -> np.ndarray:
    out = np.empty((height, width, 3), np.float32)
    for y in range(height):
        for x in range(width):
            out[y, x, 0] = np.float32((y * 3 + x) % 11) / np.float32(10)
            out[y, x, 1] = np.float32((y * 5 + x * 2) % 13) / np.float32(12)
            out[y, x, 2] = np.float32((y + x * 4) % 9) / np.float32(8)
    out[0, 0] = (np.float32(-0.2), np.float32(0.0), np.float32(1.4))
    out[0, 1] = (np.float32(0.0), np.float32(0.0), np.float32(0.0))
    return out


def check_codes(diffs: list[str], name: str, desk, phone, op: str) -> None:
    """Pixel rule on np.rint(x * float32(255)) codes, kept as int64 so values outside 0..255 do not wrap."""
    left = np.asarray(desk)
    right = np.asarray(phone)
    if left.shape != right.shape:
        diffs.append(f"{name}: shape {left.shape} != {right.shape}, op: {op}")
        return
    if left.dtype != np.float32 or right.dtype != np.float32:
        diffs.append(f"{name}: dtype {left.dtype} {right.dtype}, op: {op}")
        return
    left = np.ascontiguousarray(left)
    right = np.ascontiguousarray(right)
    if not np.all(np.isfinite(left)) or not np.all(np.isfinite(right)):
        diffs.append(f"{name}: non-finite sample, op: {op}")
        return
    delta = np.abs(
        np.rint(left * np.float32(255.0)).astype(np.int64) - np.rint(right * np.float32(255.0)).astype(np.int64)
    )
    if delta.size == 0 or int(delta.max()) == 0:
        return
    max_diff = int(delta.max())
    n_diff = int(np.count_nonzero(delta))
    fraction = n_diff / delta.size
    pct = fraction * 100.0
    if max_diff == 1 and fraction < PIXEL_FRACTION:
        print(f"{name}: ±1 on {n_diff} samples ({pct:.6f}%), op: {op}")
        return
    diffs.append(f"{name}: max {max_diff}, {n_diff} samples ({pct:.6f}%), op: {op}")


def check_f32_shape(diffs: list[str], name: str, desk, phone) -> None:
    left = np.asarray(desk)
    right = np.asarray(phone)
    if left.shape != right.shape:
        diffs.append(f"{name}: shape {left.shape} != {right.shape}")
        return
    if left.dtype != np.float32 or right.dtype != np.float32:
        diffs.append(f"{name}: dtype {left.dtype} {right.dtype}")
        return
    check_f32(diffs, name, left, right)


def hex_f32(text: str, shape) -> np.ndarray:
    return np.frombuffer(bytes.fromhex(text.strip()), dtype="<f4").copy().reshape(shape)


def hex_f64(text: str) -> np.ndarray:
    return np.frombuffer(bytes.fromhex(text.strip()), dtype="<f8").copy()


def run(diffs: list[str], name: str, probe, args: list[str]):
    try:
        return run_probe(probe, args)
    except Exception as exc:
        diffs.append(f"{name}: {exc}")
        return None


def same_file(path: Path, array: np.ndarray) -> np.ndarray:
    write_px(path, np.asarray(array))
    return read_px(path)


def write_request(path: Path, values=None, curves=None, spec=None, frame=None) -> None:
    lines = []
    for key, value in (values or {}).items():
        lines.append(f"{key}={fmt(value)}")
    for name, points in (curves or {}).items():
        flat = ",".join(fmt(n) for pair in points for n in pair)
        lines.append(f"curve.{name}={flat}")
    spec = spec or {}
    for key in ("detail", "cal", "fx", "para"):
        if key in spec and spec[key] is not None:
            lines.append(f"{key}=" + ",".join(fmt(n) for n in spec[key]))
    hsl = spec.get("hsl")
    if hsl is not None:
        if not hsl:
            lines.append("hsl=")
        for name, row in hsl.items():
            lines.append(f"hsl.{name}=" + ",".join(fmt(n) for n in row))
    wheels = spec.get("wheels")
    if wheels is not None:
        if wheels.get("blend") is not None:
            lines.append(f"wheels.blend={fmt(wheels['blend'])}")
        if wheels.get("balance") is not None:
            lines.append(f"wheels.balance={fmt(wheels['balance'])}")
        regions = wheels.get("regions") or {}
        if not regions and "blend" not in wheels and "balance" not in wheels:
            lines.append("wheels=")
        for name, row in regions.items():
            lines.append(f"wheels.{name}=" + ",".join(fmt(n) for n in row))
    if frame is not None:
        lines.append("frame=" + ",".join(str(int(n)) for n in frame))
    path.write_text("\n".join(lines) + "\n", encoding="ascii")


def main() -> int:
    parser = make_parser("Compare lc_render.py from _apply_lut through render_display.")
    args = parser.parse_args()
    missing = require_probe(args.probe)
    if missing is not None:
        return missing
    setup_desktop(args.desktop)
    from photoCulling.services.cullGrade.editing.lc_render import (
        LUMA_SRGB,
        _apply_lut,
        _calibration_matrix,
        _color,
        _display_tone_lut,
        _gamut,
        _grain,
        _luma2020,
        _slider,
        _vignette,
        render_display,
    )

    diffs: list[str] = []
    image = scene()

    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)

        def image_op(name, desk, command, exact, op):
            text = run(diffs, name, args.probe, command)
            if text is None:
                return
            try:
                phone = read_px(Path(command[-1]))
            except Exception as exc:
                diffs.append(f"{name}: {exc}")
                return
            if exact:
                check_f32_shape(diffs, name, desk, phone)
            else:
                check_codes(diffs, name, desk, phone, op)

        lut = same_file(root / "lut.px", np.asarray(_display_tone_lut(25, -40, 15), dtype=np.float32))
        lum = same_file(
            root / "lum.px",
            np.array([[0.0, 1e-8, 1e-4], [0.18, 0.5, 1.0], [1.5, 4.0, 0.01]], np.float32),
        )
        image_op(
            "applyLut np.log2",
            _apply_lut(lut, lum),
            [COMMAND, "apply-lut", str(root / "lut.px"), str(root / "lum.px"), str(root / "lut-out.px")],
            False,
            "np.log2",
        )

        cal_cases = (
            ("none", None, "-"),
            ("short", [0], "0"),
            ("zeros", [0, 0, 0, 0, 0, 0, 0], "0,0,0,0,0,0,0"),
            ("sample", [0, 10, -5, 0, 20, -10, 5], "0,10,-5,0,20,-10,5"),
            ("wide", [0, 100, -100, 50, 0, -3, 8], "0,100,-100,50,0,-3,8"),
        )
        for name, values, text in cal_cases:
            phone = run(diffs, f"calibration {name}", args.probe, [COMMAND, "calibration", text])
            if phone is None:
                continue
            desk = _calibration_matrix(values)
            body = phone.strip()
            if desk is None:
                if body != "none":
                    diffs.append(f"calibration {name}: expected none, got {body}")
                continue
            try:
                got = hex_f32(body, (3, 3))
            except Exception as exc:
                diffs.append(f"calibration {name}: {exc}")
                continue
            check_f32_shape(diffs, f"calibration {name}", np.asarray(desk, dtype=np.float32), got)

        rgb = same_file(root / "rgb.px", image)
        image_op("luma2020", _luma2020(rgb), [COMMAND, "luma", str(root / "rgb.px"), str(root / "luma.px")], True, "")

        for name, coeff in (
            ("srgb", np.asarray(LUMA_SRGB, dtype=np.float32)),
            ("custom", np.array([0.2, 0.5, 0.3], np.float32)),
        ):
            luma_path = root / f"luma-{name}.px"
            same_file(luma_path, coeff.reshape(1, 3))
            image_op(
                f"gamut {name}",
                _gamut(rgb, coeff),
                [COMMAND, "gamut", str(root / "rgb.px"), str(luma_path), str(root / f"gamut-{name}.px")],
                True,
                "",
            )

        slider_cases = (
            ("missing", "warmth", 0.5, {}),
            ("zero", "warmth", 0.5, {"warmth": 0.0}),
            ("present", "warmth", 0.5, {"warmth": 10.0, "tint": -3.0}),
            ("strength-missing", "strength", 1.0, {}),
            ("strength-zero", "strength", 1.0, {"strength": 0.0}),
        )
        for name, key, scale, values in slider_cases:
            payload = ",".join(f"{k}={fmt(v)}" for k, v in values.items())
            phone = run(diffs, f"slider {name}", args.probe, [COMMAND, "slider", key, fmt(scale), payload])
            if phone is None:
                continue
            try:
                got = hex_f64(phone)
            except Exception as exc:
                diffs.append(f"slider {name}: {exc}")
                continue
            check_f64(diffs, f"slider {name}", np.float64(_slider(values, key, scale)), got)

        image_op(
            "grain amount 0",
            _grain(rgb, 0.0, 0.2, 0.7),
            [COMMAND, "grain", str(root / "rgb.px"), "0", "0.2", "0.7", str(root / "grain0.px")],
            True,
            "",
        )
        image_op(
            "grain",
            _grain(rgb, 0.4, 0.2, 0.7),
            [COMMAND, "grain", str(root / "rgb.px"), "0.4", "0.2", "0.7", str(root / "grain.px")],
            True,
            "",
        )

        vig_cases = (
            ("zero", 0.0, 0.2, 0.0, 0.5, 0.0, None, "-", True, ""),
            ("negative", -0.4, 0.2, -0.25, 0.6, 0.3, None, "-", False, "np.sqrt/_smooth"),
            ("positive", 0.3, 0.5, 0.5, 0.4, 0.0, (1, 0, 7, 5), "1,0,7,5", False, "np.sqrt/_smooth"),
        )
        for name, amount, mid, roundness, feather, highlights, frame, frame_text, exact, op in vig_cases:
            image_op(
                f"vignette {name}",
                _vignette(rgb, amount, mid, roundness, feather, highlights, frame),
                [
                    COMMAND,
                    "vignette",
                    str(root / "rgb.px"),
                    fmt(amount),
                    fmt(mid),
                    fmt(roundness),
                    fmt(feather),
                    fmt(highlights),
                    frame_text,
                    str(root / f"vig-{name}.px"),
                ],
                exact,
                op,
            )

        hsl = {"red": [10.0, -20.0, 5.0], "blue": [0.0, 15.0, 0.0]}
        wheels = {"regions": {"shadows": [25.0, 30.0, -10.0], "global": [40.0, -15.0, 5.0]}, "blend": 40.0, "balance": 10.0}
        color_cases = (
            ("vibrance", 0.2, 0.0, None, None),
            ("saturation", 0.0, 0.3, None, None),
            ("hsl", 0.0, 0.0, hsl, None),
            ("wheels", 0.0, 0.0, None, wheels),
            ("combined", 0.15, -0.2, hsl, wheels),
        )
        for name, vibrance, saturation, hsl_arg, wheels_arg in color_cases:
            spec = {}
            if hsl_arg is not None:
                spec["hsl"] = hsl_arg
            if wheels_arg is not None:
                spec["wheels"] = wheels_arg
            request = root / f"color-{name}.txt"
            write_request(request, spec=spec)
            request_arg = str(request) if spec else "-"
            image_op(
                f"color {name}",
                _color(rgb, vibrance, saturation, hsl_arg, wheels_arg),
                [
                    COMMAND,
                    "color",
                    str(root / "rgb.px"),
                    fmt(vibrance),
                    fmt(saturation),
                    request_arg,
                    str(root / f"color-{name}.px"),
                ],
                False,
                "oklab/np.exp/np.cos",
            )

        render_cases = (
            ("neutral", {}, {}, {}, None),
            (
                "tone",
                {"contrast": 20.0, "whites": -10.0, "blacks": 5.0, "vibrance": 15.0},
                {},
                {},
                None,
            ),
            (
                "local",
                {"dehaze": 30.0, "highlights": -20.0, "shadows": 25.0, "clarity": 20.0, "texture": 15.0},
                {},
                {"detail": [20.0, 0.0, 0.0, 0.0, 0.0, 0.0]},
                None,
            ),
            (
                "full",
                {
                    "exposure": 10.0,
                    "warmth": 8.0,
                    "tint": -4.0,
                    "contrast": 12.0,
                    "saturation": 10.0,
                    "vignette": -20.0,
                    "fade": 5.0,
                    "grain": 30.0,
                },
                {"luma": [(0.0, 0.0), (0.25, 0.5), (1.0, 1.0)]},
                {
                    "cal": [0.0, 10.0, -5.0, 0.0, 20.0, -10.0, 5.0],
                    "hsl": hsl,
                    "wheels": wheels,
                    "fx": [40.0, 10.0, 60.0, 20.0, 30.0, 70.0],
                    "para": [10, 0, 0, 0, 25, 50, 75],
                },
                (1, 0, 7, 5),
            ),
            ("strength50", {"strength": 50.0, "exposure": 20.0, "contrast": 40.0}, {}, {"hsl": hsl, "wheels": wheels}, None),
            ("strength0", {"strength": 0.0, "exposure": 20.0, "contrast": 40.0}, {}, {"hsl": hsl}, None),
        )
        for name, values, curves, spec, frame in render_cases:
            request = root / f"render-{name}.txt"
            write_request(request, values, curves, spec, frame)
            image_op(
                f"render {name}",
                render_display(rgb, values, curves, spec, frame),
                [COMMAND, "render", str(root / "rgb.px"), str(request), str(root / f"render-{name}.px")],
                False,
                "render_display (log2, exp2, GaussianBlur, oklab, curves)",
            )

    return print_total(diffs)


if __name__ == "__main__":
    raise SystemExit(main())
