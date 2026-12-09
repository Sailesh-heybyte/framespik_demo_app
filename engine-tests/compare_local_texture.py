"""Desktop local_ops.clarity / texture / local_contrast against the edit-local_texture probe.

Images are float32 in 0..1. Amount 0 is bit-exact (the function returns the same picture).
Any other result is compared as 8-bit pixels: np.rint(x * 255) then the pixel rule.
The four tuning dicts are float64 (1e-12 relative).

  python engine-tests/compare_local_texture.py --desktop <django> --probe <fpk_probe>
"""

from __future__ import annotations

import sys
import tempfile
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent))

from edit_compare_common import (  # noqa: E402
    check_f32,
    check_f64,
    check_pixels,
    float64_bits,
    make_parser,
    print_total,
    read_px,
    require_probe,
    run_probe,
    same_f32,
    setup_desktop,
    write_px,
)

KEYS = ("radius", "eps", "gain", "width", "saturation", "centre", "fine", "fine_radius")
OPS = ("clarity_up", "clarity_down", "texture_up", "texture_down")


def to_u8(image: np.ndarray) -> np.ndarray:
    """Same rounding the grade uses when it stores a picture: rint of float32 * 255."""
    x = np.asarray(image, dtype=np.float32)
    y = np.rint(x * np.float32(255.0))
    return np.clip(y, 0, 255).astype(np.uint8)


def ramp(h: int, w: int) -> np.ndarray:
    x = np.linspace(0.02, 0.97, w, dtype=np.float32)[None, :]
    y = np.linspace(0.04, 0.9, h, dtype=np.float32)[:, None]
    rgb = np.empty((h, w, 3), np.float32)
    rgb[..., 0] = np.broadcast_to(x, (h, w))
    rgb[..., 1] = np.broadcast_to(y, (h, w))
    rgb[..., 2] = np.float32(0.35)
    return np.ascontiguousarray(rgb)


def checker(h: int, w: int, period: int = 2) -> np.ndarray:
    yy, xx = np.indices((h, w))
    bit = ((xx // period + yy // period) & 1).astype(np.float32)
    rgb = np.empty((h, w, 3), np.float32)
    rgb[..., 0] = np.float32(0.15) + np.float32(0.7) * bit
    rgb[..., 1] = np.float32(0.25) + np.float32(0.5) * bit
    rgb[..., 2] = np.float32(0.45) - np.float32(0.2) * bit
    return np.ascontiguousarray(rgb)


def coloured(h: int, w: int, rgb_value) -> np.ndarray:
    image = np.zeros((h, w, 3), np.float32)
    image[..., 0] = np.float32(rgb_value[0])
    image[..., 1] = np.float32(rgb_value[1])
    image[..., 2] = np.float32(rgb_value[2])
    return image


def noise(h: int, w: int, seed: int) -> np.ndarray:
    rng = np.random.default_rng(seed)
    return np.ascontiguousarray(rng.random((h, w, 3), dtype=np.float32) * np.float32(0.85) + np.float32(0.05))


def desktop_call(local_ops, op: str, image, amount: float, params, space: str):
    if op == "local_contrast":
        return local_ops.local_contrast(image, amount, params, space)
    if op == "clarity":
        return local_ops.clarity(image, amount, params, space)
    if op == "texture":
        return local_ops.texture(image, amount, params, space)
    raise ValueError(op)


def run_case(diffs, local_ops, probe, folder: Path, label: str, op: str, image, amount: float, space: str,
             tuning: str, params) -> None:
    src = folder / f"{label}-in.px"
    dst = folder / f"{label}-out.px"
    write_px(src, np.ascontiguousarray(image, dtype=np.float32))
    desk = desktop_call(local_ops, op, image, amount, params, space)
    args = ["edit-local_texture", "run", op, str(src), str(dst), float64_bits(amount), space, tuning]
    if params is not None:
        args.extend(float64_bits(params[key]) for key in KEYS)
    run_probe(probe, args)
    phone = read_px(dst)
    if phone.shape != desk.shape or phone.dtype != np.float32:
        diffs.append(f"{label}: probe {phone.shape} {phone.dtype} != desktop {desk.shape} {desk.dtype}")
        return
    if amount == 0.0:
        check_f32(diffs, label, desk, phone)
        return
    if same_f32(desk, phone):
        return
    check_pixels(diffs, label, to_u8(desk), to_u8(phone), f"local_ops.{op} (cv2.blur, float32 np.power/np.exp)")


def check_tuning(diffs, probe, tuning: Path) -> None:
    from photoCulling.services.cullGrade.editing import local_ops

    local_ops.forget()
    stored = local_ops.tuning()
    for name in OPS:
        text = run_probe(probe, ["edit-local_texture", "tune", str(tuning), name]).strip().split()
        if len(text) != 8:
            diffs.append(f"tuning {name}: probe returned {len(text)} values")
            continue
        for key, hex_value in zip(KEYS, text):
            phone = np.frombuffer(bytes.fromhex(hex_value), dtype="<f8")[0]
            check_f64(diffs, f"tuning {name}.{key}", stored[name][key], phone)
    # Missing file: built-in defaults, not the JSON.
    local_ops.forget()
    # The desktop function always reads the real file when it is present, so the defaults are the
    # literals in local_ops.DEFAULTS, compared by passing them as an explicit dict is a different
    # test. Here the probe is asked for the missing-file path.
    defaults = {
        "clarity_up": local_ops.DEFAULTS["clarity_up"],
        "clarity_down": local_ops.DEFAULTS["clarity_down"],
        "texture_up": local_ops.DEFAULTS["texture_up"],
        "texture_down": local_ops.DEFAULTS["texture_down"],
    }
    for name in OPS:
        text = run_probe(probe, ["edit-local_texture", "tune", "-", name]).strip().split()
        if len(text) != 8:
            diffs.append(f"defaults {name}: probe returned {len(text)} values")
            continue
        for key, hex_value in zip(KEYS, text):
            phone = np.frombuffer(bytes.fromhex(hex_value), dtype="<f8")[0]
            check_f64(diffs, f"defaults {name}.{key}", defaults[name][key], phone)


def main() -> int:
    parser = make_parser("Compare local_ops clarity, texture, and local_contrast to the C++ probe.")
    args = parser.parse_args()
    missing = require_probe(args.probe)
    if missing is not None:
        return missing
    setup_desktop(args.desktop)
    tuning = Path(args.desktop) / "photoCulling" / "data" / "local_tuning.json"
    if not tuning.is_file():
        from edit_compare_common import not_run

        return not_run(f"missing {tuning}")
    from photoCulling.services.cullGrade.editing import local_ops

    local_ops.forget()
    diffs: list[str] = []
    check_tuning(diffs, args.probe, tuning)

    picture = ramp(12, 16)
    grain = checker(40, 50)
    speck = noise(18, 22, 20)
    flat = coloured(6, 8, (0.7, 0.3, 0.2))
    half = {
        "radius": 0.05,  # 0.05 * 50 == 2.5, Python round -> 2 (half even)
        "eps": 0.01,
        "gain": 1.0,
        "width": 0.35,
        "saturation": 0.0,
        "centre": 0.5,
        "fine": 0.0,
        "fine_radius": 0.004,
    }
    half_far = dict(half)
    half_far["radius"] = 4.5 / 50.0  # product 4.5, Python round -> 4
    narrow = {
        "radius": 0.02,
        "eps": 0.002,
        "gain": 0.8,
        "width": 1e-6,  # max(width, 1e-3) keeps the floor
        "saturation": 0.2,
        "centre": 0.4,
        "fine": 0.35,
        "fine_radius": 0.008,
    }
    no_sat = dict(half)
    no_sat["saturation"] = 0.0
    no_sat["gain"] = 0.8
    no_sat["radius"] = 0.03

    tuning_s = str(tuning)
    cases = [
        ("clarity-zero", "clarity", picture, 0.0, "srgb", "-", None),
        ("texture-zero", "texture", speck, 0.0, "prophoto", "-", None),
        ("clarity-up", "clarity", picture, 0.75, "srgb", tuning_s, None),
        ("clarity-down", "clarity", speck, -0.4, "srgb", tuning_s, None),
        ("texture-up", "texture", grain, 0.6, "srgb", tuning_s, None),
        ("texture-down", "texture", picture, -1.0, "prophoto", tuning_s, None),
        ("clarity-flat", "clarity", flat, 0.5, "srgb", tuning_s, None),
        ("texture-flat", "texture", flat, -0.8, "srgb", tuning_s, None),
        ("lc-half-2.5", "local_contrast", grain, 0.7, "srgb", "-", half),
        ("lc-half-4.5", "local_contrast", grain, -0.55, "srgb", "-", half_far),
        ("lc-narrow-fine", "local_contrast", picture, 0.45, "prophoto", "-", narrow),
        ("lc-sat-one", "local_contrast", speck, 0.3, "srgb", "-", no_sat),
        ("clarity-explicit", "clarity", picture, 0.2, "srgb", "-", half),
        ("texture-explicit", "texture", grain, -0.2, "srgb", "-", no_sat),
    ]
    with tempfile.TemporaryDirectory(prefix="fpk-local-texture-") as folder:
        root = Path(folder)
        for label, op, image, amount, space, tune, params in cases:
            run_case(diffs, local_ops, args.probe, root, label, op, image, amount, space, tune, params)
    return print_total(diffs)


if __name__ == "__main__":
    raise SystemExit(main())
