"""Desktop local_ops.dehaze against the edit-local_dehaze probe.

Float32 pictures that match bit for bit are a pass. Otherwise the picture is
quantised with round-half-even ``np.rint(clip(x)*255)`` and judged by the pixel
rule (±1 on fewer than 0.1% of pixels, op named; a difference of 2 or more fails).
Tuning numbers are float64 (relative 1e-12). Amount 0 must be bit-exact.
"""

from __future__ import annotations

import tempfile
from pathlib import Path

import numpy as np

from edit_compare_common import (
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

UP_KEYS = ("omega", "window", "smooth", "t_min", "saturation", "gamma", "air_top", "air_tint", "air_gain")
DOWN_KEYS = ("haze", "saturation", "gamma", "air_top", "air_tint", "air_gain")

# cv2.blur / cv2.erode, float32 np.power (powf), and np.argpartition (scalar introselect).
OP = "local_ops.dehaze (cv2.blur, cv2.erode, np.power/powf, np.argpartition)"


def to_u8(image: np.ndarray) -> np.ndarray:
    x = np.nan_to_num(np.asarray(image), nan=0.0, posinf=1.0, neginf=0.0)
    x = np.clip(x, 0.0, 1.0)
    return np.clip(np.rint(x * 255.0), 0, 255).astype(np.uint8)


def ramp(height: int, width: int) -> np.ndarray:
    return np.linspace(0.0, 1.0, height * width * 3, dtype=np.float32).reshape(height, width, 3)


def photo(height: int, width: int, seed: int) -> np.ndarray:
    rng = np.random.default_rng(seed)
    base = np.linspace(0.05, 0.95, width, dtype=np.float32)[None, :, None] * np.ones((height, 1, 3), dtype=np.float32)
    noise = rng.normal(0.0, 0.03, base.shape).astype(np.float32)
    tint = np.array([1.0, 0.8, 0.6], dtype=np.float32)
    return np.clip(base + noise * tint, 0.0, 1.0).astype(np.float32)


def ties(height: int, width: int) -> np.ndarray:
    image = np.zeros((height, width, 3), dtype=np.float32)
    image[::2] = 0.85
    image[1::2] = 0.15
    image[:, :, 1] = 0.4
    return image


def check_image(diffs: list[str], name: str, desk: np.ndarray, phone: np.ndarray, amount: float) -> None:
    if desk.shape != phone.shape or desk.dtype != np.float32 or phone.dtype != np.float32:
        diffs.append(f"{name}: shape/dtype {phone.shape} {phone.dtype} != {desk.shape} {desk.dtype}, op: {OP}")
        return
    if amount == 0.0 or same_f32(desk, phone):
        if amount == 0.0:
            check_f32(diffs, name, desk, phone)
        return
    before = len(diffs)
    left = to_u8(desk)
    right = to_u8(phone)
    check_pixels(diffs, name, left, right, OP)
    if len(diffs) == before and not np.array_equal(left, right):
        return
    if len(diffs) == before and left.tobytes() == right.tobytes() and not same_f32(desk, phone):
        print(f"{name}: float32 bits differ, 8-bit pixels identical, op: {OP}")


def pairs(params: dict) -> list[str]:
    return [f"{key}={float64_bits(params[key])}" for key in params]


def run_case(diffs, local_ops, probe, folder: Path, label: str, image, amount: float, space: str, tuning: str,
             params) -> None:
    src = folder / f"{label}-in.px"
    dst = folder / f"{label}-out.px"
    write_px(src, np.ascontiguousarray(image, dtype=np.float32))
    desk = local_ops.dehaze(image, amount, params, space)
    args = ["edit-local_dehaze", "run", str(src), str(dst), float64_bits(amount), space, tuning]
    if params is not None:
        args.extend(pairs(params))
    run_probe(probe, args)
    phone = read_px(dst)
    check_image(diffs, label, np.asarray(desk, dtype=np.float32), phone, amount)


def check_tuning(diffs, probe, tuning: Path, local_ops) -> None:
    local_ops.forget()
    stored = local_ops.tuning()
    for name, keys in (("dehaze_up", UP_KEYS), ("dehaze_down", DOWN_KEYS)):
        text = run_probe(probe, ["edit-local_dehaze", "tune", str(tuning), name]).split()
        if len(text) != len(keys):
            diffs.append(f"tuning {name}: probe returned {len(text)} values")
            continue
        for key, hex_value in zip(keys, text):
            phone = np.frombuffer(bytes.fromhex(hex_value), dtype="<f8")[0]
            check_f64(diffs, f"tuning {name}.{key}", stored[name][key], phone)
    for name, keys in (("dehaze_up", UP_KEYS), ("dehaze_down", DOWN_KEYS)):
        text = run_probe(probe, ["edit-local_dehaze", "tune", "-", name]).split()
        if len(text) != len(keys):
            diffs.append(f"defaults {name}: probe returned {len(text)} values")
            continue
        for key, hex_value in zip(keys, text):
            phone = np.frombuffer(bytes.fromhex(hex_value), dtype="<f8")[0]
            check_f64(diffs, f"defaults {name}.{key}", local_ops.DEFAULTS[name][key], phone)


def main() -> int:
    parser = make_parser("Compare local_ops.dehaze to the C++ probe.")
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

    diffs: list[str] = []
    check_tuning(diffs, args.probe, tuning, local_ops)

    # window 0.025 * long edge 100 = 2.5. Python round is 2 (half even); round-half-away would be 3.
    half = {
        "omega": 0.6,
        "window": 0.025,
        "smooth": 0.03,
        "t_min": 0.25,
        "saturation": 0.15,
        "gamma": 0.8,
        "air_top": 0.01,
        "air_tint": 1.2,
        "air_gain": 0.9,
    }
    down = {
        "haze": 0.5,
        "saturation": 0.0,
        "gamma": 1.0,
        "air_top": 0.02,
        "air_tint": 1.0,
        "air_gain": 1.0,
    }
    tuning_s = str(tuning)
    cases = [
        ("zero", ramp(8, 8), 0.0, "srgb", "-", None),
        ("neg-zero", ramp(8, 8), -0.0, "srgb", "-", None),
        ("up-ramp", ramp(8, 8), 0.5, "srgb", tuning_s, None),
        ("down-photo", photo(48, 64, 4), -0.5, "srgb", tuning_s, None),
        ("up-prophoto", photo(16, 16, 7), 1.0, "prophoto", tuning_s, None),
        ("down-flat", np.full((24, 24, 3), 0.45, dtype=np.float32), -1.0, "srgb", tuning_s, None),
        ("up-ties", ties(90, 70), 0.35, "srgb", tuning_s, None),
        ("half-even-window", photo(80, 100, 3), 0.4, "srgb", "-", half),
        ("down-explicit", photo(40, 30, 9), -0.3, "prophoto", "-", down),
        ("up-full", photo(48, 64, 4), 1.0, "srgb", tuning_s, None),
    ]
    with tempfile.TemporaryDirectory(prefix="fpk-local-dehaze-") as folder:
        root = Path(folder)
        for label, image, amount, space, tune, params in cases:
            run_case(diffs, local_ops, args.probe, root, label, image, amount, space, tune, params)
    return print_total(diffs)


if __name__ == "__main__":
    raise SystemExit(main())
