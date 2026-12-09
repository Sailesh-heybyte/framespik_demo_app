"""Desktop vs probe for lc_render.py lines 1–200.

    python engine-tests/compare_lc_render_a.py --desktop <desktop v5.0.3>/resources/django --probe <fpk_probe>

Float32 values are bit-exact. Float64 values use a relative tolerance of 1e-12.
There is no uint8 image in this slice. GaussianBlur is named when a float plane is compared.
"""

from __future__ import annotations

import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

import numpy as np

from edit_compare_common import (
    check_f32,
    check_f64,
    make_parser,
    read_px,
    require_probe,
    run_probe,
    setup_desktop,
    write_px,
    print_total,
)


def fmt(value) -> str:
    return format(float(value), ".17g")


def f64_hex(text: str, shape) -> np.ndarray:
    values = np.frombuffer(bytes.fromhex(text.strip()), dtype="<f8").copy()
    return values.reshape(shape)


def lines_of(text: str) -> dict[str, str]:
    rows = {}
    for line in text.splitlines():
        parts = line.split(None, 1)
        if len(parts) == 2:
            rows[parts[0]] = parts[1].strip()
    return rows


def check_f32_shape(diffs: list[str], name: str, desk, phone) -> None:
    left = np.asarray(desk)
    right = np.asarray(phone)
    if left.shape != right.shape:
        diffs.append(f"{name}: shape {left.shape} != {right.shape}")
        return
    if left.dtype != np.float32 or right.dtype != np.float32:
        diffs.append(f"{name}: dtype {left.dtype} != {right.dtype}")
        return
    check_f32(diffs, name, left, right)


def check_scalar_f64(diffs: list[str], name: str, desk: float, phone: np.ndarray) -> None:
    check_f64(diffs, name, np.asarray(desk, dtype=np.float64), np.asarray(phone, dtype=np.float64).reshape(()))


def call_px(probe, op: str, scalars: list[float], arrays: list[np.ndarray], nout: int) -> list[np.ndarray]:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        command = ["edit-lc_render_a", op, *[fmt(value) for value in scalars]]
        for index, array in enumerate(arrays):
            path = root / f"in{index}.px"
            write_px(path, np.asarray(array))
            command.append(str(path))
        outs = []
        for index in range(nout):
            path = root / f"out{index}.px"
            command.append(str(path))
            outs.append(path)
        run_probe(probe, command)
        return [read_px(path) for path in outs]


def main() -> int:
    parser = make_parser("Compare lc_render.py lines 1-200 with the C++ probe.")
    args = parser.parse_args()
    missing = require_probe(args.probe)
    if missing is not None:
        return missing
    setup_desktop(args.desktop)
    from photoCulling.services.cullGrade.editing import lc_render as desk

    diffs: list[str] = []
    rows = lines_of(run_probe(args.probe, ["edit-lc_render_a", "consts"]))
    scalars = {
        "GREY": desk.GREY,
        "LUT_MIN_EV": desk.LUT_MIN_EV,
        "LUT_MAX_EV": desk.LUT_MAX_EV,
        "PI": desk.PI,
        "TAU": desk.TAU,
        "CALIB_HUE": desk.CALIB_HUE,
        "CALIB_SAT": desk.CALIB_SAT,
        "BASE_EPS": desk.BASE_EPS,
        "CLARITY_EPS": desk.CLARITY_EPS,
        "SKIN_HUE": desk.SKIN_HUE,
    }
    for name, value in scalars.items():
        check_scalar_f64(diffs, name, value, f64_hex(rows[name], ()))
    if int(rows["LUT_N"]) != desk.LUT_N:
        diffs.append(f"LUT_N: {rows['LUT_N']} != {desk.LUT_N}")
    if tuple(rows["MIXER"].split(",")) != desk.MIXER:
        diffs.append("MIXER: names differ")
    check_f32(diffs, "LUMA_2020", desk.LUMA_2020, rows["LUMA_2020"])
    check_f32(diffs, "LUMA_SRGB", desk.LUMA_SRGB, rows["LUMA_SRGB"])
    check_f32(diffs, "BAND_HUES np.cbrt/np.arctan2", desk.BAND_HUES, rows["BAND_HUES"])
    check_f64(diffs, "MIXER_HUES_DEG", desk.MIXER_HUES_DEG, f64_hex(rows["MIXER_HUES_DEG"], (8,)))
    pairs = (
        ("SRGB_XYZ", desk._SRGB_XYZ),
        ("REC_XYZ", desk._REC_XYZ),
        ("XYZ_TO_LMS", desk._XYZ_TO_LMS),
        ("LMS_TO_LAB", desk._LMS_TO_LAB),
    )
    for name, value in pairs:
        check_f64(diffs, name, value, f64_hex(rows[name], (3, 3)))
    floats = (
        ("SRGB_TO_REC", desk.SRGB_TO_REC),
        ("REC_TO_SRGB", desk.REC_TO_SRGB),
        ("TO_LMS", desk._TO_LMS),
        ("FROM_LMS", desk._FROM_LMS),
        ("TO_LAB", desk._TO_LAB),
        ("FROM_LAB", desk._FROM_LAB),
    )
    for name, value in floats:
        check_f32(diffs, name, value, rows[name])

    for x, y in ((0.64, 0.33), (0.708, 0.292), (0.5, 0.5), (0.15, 0.06)):
        got = f64_hex(run_probe(args.probe, ["edit-lc_render_a", "xy", fmt(x), fmt(y)]), (3,))
        check_f64(diffs, f"xyXyz({x},{y})", desk._xy_xyz(x, y), got)

    xyz_cases = (
        ([(0.64, 0.33), (0.30, 0.60), (0.15, 0.06)], (0.3127, 0.3290)),
        ([(0.708, 0.292), (0.170, 0.797), (0.131, 0.046)], (0.3127, 0.3290)),
        ([(0.68, 0.32), (0.265, 0.69), (0.15, 0.06)], (0.3127, 0.3290)),
    )
    for primaries, white in xyz_cases:
        numbers = [n for pair in primaries for n in pair] + list(white)
        got = f64_hex(run_probe(args.probe, ["edit-lc_render_a", "xyz", *[fmt(n) for n in numbers]]), (3, 3))
        check_f64(diffs, f"rgbToXyz{primaries[0]}", desk._rgb_to_xyz(primaries, white), got)

    base = np.linspace(0.0, 1.0, 48, dtype=np.float32).reshape(4, 4, 3)
    base[0, 0] = (-0.2, 0.0, 1.2)
    base[0, 1] = (0.04045, 0.0031308, 0.5)
    base[1, 0] = (0.0, 1.0, 0.04045)
    row = np.array(
        [[0.2, 0.4, 0.1], [1.0, 0.0, 0.0], [0.0, 1.0, 0.0], [0.0, 0.0, 1.0]],
        dtype=np.float32,
    )
    for name, matrix, rgb in (
        ("mul SRGB_TO_REC", desk.SRGB_TO_REC, base),
        ("mul TO_LMS rows", desk._TO_LMS, row),
        ("mul float64", desk.SRGB_TO_REC.astype(np.float64), base.astype(np.float64)),
    ):
        phone = call_px(args.probe, "mul", [], [matrix, rgb], 1)[0]
        check_f32_shape(diffs, f"{name} np.einsum", desk._mul(matrix, rgb), phone)

    plane = np.array(
        [0.0, 0.04045, 0.0404501, 0.0031308, 0.5, 1.0, -0.1, 1.2, 0.040449],
        dtype=np.float32,
    ).reshape(3, 3)
    for tag, encoded in (("f32", plane), ("f64", plane.astype(np.float64))):
        phone = call_px(args.probe, "srgb-to-linear", [], [encoded], 1)[0]
        check_f32_shape(diffs, f"srgbToLinear {tag} np.power", desk._srgb_to_linear(encoded), phone)
        phone = call_px(args.probe, "linear-to-srgb", [], [encoded], 1)[0]
        check_f32_shape(diffs, f"linearToSrgb {tag} np.power", desk._linear_to_srgb(encoded), phone)

    hue = np.linspace(-np.pi, np.pi, 20, dtype=np.float32).reshape(4, 5)
    hue[0, 0] = np.float32(0.0)
    hue[0, 1] = np.float32(-0.0)
    for tag, values, edges in (
        ("f32", hue, (0.0, 0.45)),
        ("f32-zero", hue, (1.0, 1.0)),
        ("f64", hue.astype(np.float64), (-1.0, 2.5)),
    ):
        phone = call_px(args.probe, "smooth", list(edges), [values], 1)[0]
        got = desk._smooth(edges[0], edges[1], values)
        if values.dtype == np.float64:
            check_f64(diffs, f"smooth {tag}", got, phone)
        else:
            check_f32_shape(diffs, f"smooth {tag}", got, phone)

    field = ((np.arange(35, dtype=np.float32).reshape(5, 7) * 17.0) % 97.0) / 97.0
    for sigma, src, tag in (
        (0.4, field, "f32-copy"),
        (0.0, field, "f32-zero"),
        (-1.0, field, "f32-neg"),
        (1.25, field, "f32"),
        (0.41, field, "f32-small"),
        (1.25, field.astype(np.float64), "f64"),
    ):
        phone = call_px(args.probe, "blur", [sigma], [src], 1)[0]
        got = desk._blur(src, sigma)
        if src.dtype == np.float64:
            check_f64(diffs, f"blur {tag} cv2.GaussianBlur", got, phone)
        else:
            check_f32_shape(diffs, f"blur {tag} cv2.GaussianBlur", got, phone)
    for sigma, eps, src, tag in (
        (1.25, 0.35, field, "f32"),
        (0.3, 0.8, field, "f32-copy"),
        (1.25, 0.35, field.astype(np.float64), "f64"),
    ):
        phone = call_px(args.probe, "guided", [sigma, eps], [src], 1)[0]
        got = desk._guided(src, sigma, eps)
        if src.dtype == np.float64:
            check_f64(diffs, f"guided {tag} cv2.GaussianBlur", got, phone)
        else:
            check_f32_shape(diffs, f"guided {tag} cv2.GaussianBlur", got, phone)

    for name, rgb in (("image", base), ("rows", row), ("f64", base.astype(np.float64))):
        phone = call_px(args.probe, "oklab-from", [], [rgb], 1)[0]
        lab = desk._oklab_from_2020(rgb)
        check_f32_shape(diffs, f"oklabFrom2020 {name} np.cbrt", lab, phone)
        back = call_px(args.probe, "oklab-to", [], [lab], 1)[0]
        check_f32_shape(diffs, f"oklabTo2020 {name}", desk._oklab_to_2020(lab), back)

    lab = desk._oklab_from_2020(base)
    light, chroma, angle = desk._lab_to_lch(lab)
    parts = call_px(args.probe, "lab-to-lch", [], [lab], 3)
    check_f32_shape(diffs, "labToLch light np.hypot", light, parts[0])
    check_f32_shape(diffs, "labToLch chroma np.hypot", chroma, parts[1])
    check_f32_shape(diffs, "labToLch hue np.arctan2", angle, parts[2])
    stacked = call_px(args.probe, "lch-to-lab", [], [light, chroma, angle], 1)[0]
    check_f32_shape(diffs, "lchToLab np.cos", desk._lch_to_lab(light, chroma, angle), stacked)

    degrees = (0.0, 25.0, 30.0, 59.999, 60.0, 120.0, 180.0, 225.0, 270.0, 315.0, 359.9, 360.0, -10.0, 400.0)
    for deg in degrees:
        got = run_probe(args.probe, ["edit-lc_render_a", "hsv", fmt(deg)]).strip()
        check_f32(diffs, f"hsvToRgb({deg})", desk._hsv_to_rgb(deg), got)
        hue_hex = run_probe(args.probe, ["edit-lc_render_a", "oklch", fmt(deg)]).strip()
        check_scalar_f64(diffs, f"oklchHue({deg}) np.arctan2", desk._oklch_hue(deg), f64_hex(hue_hex, ()))

    for tag, values in (("f32", hue), ("f64", hue.astype(np.float64))):
        phone = call_px(args.probe, "wrap", [], [values], 1)[0]
        got = desk._wrap(values)
        if values.dtype == np.float64:
            check_f64(diffs, f"wrap {tag}", got, phone)
        else:
            check_f32_shape(diffs, f"wrap {tag}", got, phone)
        weights = call_px(args.probe, "bands", [], [values], 1)[0]
        check_f32_shape(diffs, f"bandWeights {tag} np.cos", desk._band_weights(values), weights)

    for contrast, whites, blacks in ((0.0, 0.0, 0.0), (40.0, -20.0, 15.0), (-100.0, 100.0, -50.0), (0.0, 10.0, 0.0)):
        phone = call_px(args.probe, "lut", [contrast, whites, blacks], [], 1)[0].reshape(-1)
        got = desk._display_tone_lut(contrast, whites, blacks)
        check_f32(diffs, f"displayToneLut({contrast},{whites},{blacks}) python pow", got, phone)

    return print_total(diffs)


if __name__ == "__main__":
    raise SystemExit(main())
