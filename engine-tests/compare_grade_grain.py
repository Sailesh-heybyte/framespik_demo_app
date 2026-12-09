"""Desktop `grade._grain` against `fpk_probe edit-grade-grain`.

A path with no cv2.resize and no cv2.GaussianBlur is bit-exact float32, or
float64 within 1e-12 relative. A path that resizes or blurs is judged as pixels:
quantize with the same `np.rint(x * 255)` `apply_grade` uses, then the pixel
rule. The named op is the OpenCV call on that path.

Host run: **NOT RUN** until `fpk_probe` exists. This script does not invent a total.
"""

from __future__ import annotations

import tempfile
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

RASTER = {".jpg", ".jpeg", ".png", ".tif", ".tiff"}


def grain_ops(h: int, w: int, size, rough) -> list[str]:
    """The OpenCV calls `_grain` makes for this shape. Same arithmetic as grade.py:799."""
    edge = 900
    if size is not None and size != 25:
        edge = max(80.0, 900 * (1.35 - size / 100.0))
    step = max(1.0, min(h, w) / edge)
    small = (max(2, int(h / step)), max(2, int(w / step)))
    ops: list[str] = []
    if small != (h, w):
        ops.append("cv2.resize INTER_LINEAR")
    if rough is not None and rough != 50 and rough < 50:
        ops.append("cv2.GaussianBlur ksize (0, 0) sigmaY 0 BORDER_DEFAULT")
    return ops


def quantize(image: np.ndarray) -> np.ndarray:
    """grade.py:184 `np.clip(np.rint(nan_to_num(x) * 255.0), 0, 255)`."""
    finished = np.nan_to_num(np.asarray(image), nan=0.0, posinf=1.0, neginf=0.0)
    return np.clip(np.rint(finished * 255.0), 0, 255).astype(np.uint8)


def ramp(h: int, w: int, dtype) -> np.ndarray:
    y = np.arange(h, dtype=np.float64) / max(h - 1, 1)
    x = np.arange(w, dtype=np.float64) / max(w - 1, 1)
    red = np.repeat(y[:, None], w, axis=1)
    green = np.repeat(x[None, :], h, axis=0)
    blue = 0.5 * red + 0.5 * green
    rgb = np.stack([red, green, blue], axis=-1)
    rgb = np.ascontiguousarray(rgb.astype(dtype, copy=False))
    rgb[0, 0] = 0
    rgb[0, -1] = 1
    return rgb


def pair() -> np.ndarray:
    return np.array(
        [
            [[0.0, 0.0, 0.0], [1.0, 1.0, 1.0]],
            [[0.25, 0.5, 0.75], [0.5, 0.5, 0.5]],
        ],
        dtype=np.float32,
    )


def check_array(diffs: list[str], name: str, desk: np.ndarray, phone: np.ndarray, ops: list[str]) -> None:
    if desk.shape != phone.shape or desk.dtype != phone.dtype:
        diffs.append(f"{name}: shape/dtype {desk.shape} {desk.dtype} != {phone.shape} {phone.dtype}")
        return
    if not ops:
        if desk.dtype == np.float32:
            check_f32(diffs, name, desk, phone)
        elif desk.dtype == np.float64:
            check_f64(diffs, name, desk, phone)
        else:
            diffs.append(f"{name}: dtype {desk.dtype}")
        return
    check_pixels(diffs, name, quantize(desk), quantize(phone), "; ".join(ops))


def probe_image(probe, in_path: Path, out_path: Path, amount: float, size, rough) -> np.ndarray:
    run_probe(
        probe,
        [
            "edit-grade-grain",
            str(in_path),
            str(out_path),
            format(float(amount), ".17g"),
            "none" if size is None else str(int(size)),
            "none" if rough is None else str(int(rough)),
        ],
    )
    return read_px(out_path)


def run_case(probe, grain, root: Path, diffs: list[str], name: str, image: np.ndarray, amount: float, size, rough) -> None:
    ops = grain_ops(image.shape[0], image.shape[1], size, rough)
    in_path = root / f"{name}-in.px"
    out_path = root / f"{name}-out.px"
    write_px(in_path, image)
    desk = grain(image, amount, size, rough)
    try:
        phone = probe_image(probe, in_path, out_path, amount, size, rough)
    except RuntimeError as exc:
        diffs.append(f"{name}: probe {exc}")
        return
    check_array(diffs, name, np.asarray(desk), phone, ops)


def run_throw(probe, grain, root: Path, diffs: list[str]) -> None:
    """A 0-row image reaches cv2.resize and the desktop raises. The probe must fail too."""
    image = np.zeros((0, 5, 3), np.float32)
    in_path = root / "empty-in.px"
    out_path = root / "empty-out.px"
    write_px(in_path, image)
    desk_err = None
    try:
        grain(image, 0.5, None, None)
    except Exception as exc:
        desk_err = type(exc).__name__
    phone_err = None
    try:
        probe_image(probe, in_path, out_path, 0.5, None, None)
    except RuntimeError as exc:
        phone_err = str(exc)
    if desk_err and phone_err:
        return
    if desk_err:
        diffs.append(f"empty-0x5: desktop raised {desk_err}, probe returned an image")
    elif phone_err:
        diffs.append(f"empty-0x5: probe failed ({phone_err}), desktop returned an image")
    else:
        diffs.append("empty-0x5: both returned an image")


def main() -> int:
    args = make_parser("grade.py _grain against edit-grade-grain").parse_args()
    missing = require_probe(args.probe)
    if missing is not None:
        return missing
    setup_desktop(args.desktop)
    from photoCulling.services.cullGrade.editing.grade import _grain

    diffs: list[str] = []
    cases = [
        ("pair-plain", pair(), 0.5, None, None),
        ("pair-blur", pair(), 0.5, None, 0),
        ("pair-rough100", pair(), 0.5, None, 100),
        ("pair-size25-rough50", pair(), 0.5, 25, 50),
        ("ramp5x7-zero", ramp(5, 7, np.float32), 0.0, None, None),
        ("ramp5x7-neg", ramp(5, 7, np.float32), -0.25, None, None),
        ("ramp17x13", ramp(17, 13, np.float32), 0.4, None, None),
        ("ramp128x96-rough49", ramp(128, 96, np.float32), 0.8, None, 49),
        ("ramp32x18-rough51", ramp(32, 18, np.float32), 0.8, None, 51),
        ("ramp128x96-blur", ramp(128, 96, np.float32), 1.0, None, 0),
        ("ramp128x96-rough100", ramp(128, 96, np.float32), 0.8, None, 100),
        ("ramp1x8", ramp(1, 8, np.float32), 0.5, None, None),
        ("ramp400x320-size100", ramp(400, 320, np.float32), 0.55, 100, None),
        ("ramp400x320-size100-rough10", ramp(400, 320, np.float32), 0.55, 100, 10),
        ("ramp910x905", ramp(910, 905, np.float32), 0.35, None, None),
        ("ramp6x5-f64", ramp(6, 5, np.float64), 0.2, None, None),
        ("ramp6x5-f64-rough80", ramp(6, 5, np.float64), 0.3, None, 80),
        ("ramp400x320-f64-size100", ramp(400, 320, np.float64), 0.55, 100, None),
    ]
    with tempfile.TemporaryDirectory(prefix="fpk-grade-grain-") as tmp:
        root = Path(tmp)
        for name, image, amount, size, rough in cases:
            run_case(args.probe, _grain, root, diffs, name, image, amount, size, rough)
        run_throw(args.probe, _grain, root, diffs)
        if args.photos:
            from PIL import Image

            for photo in iter_photos(args.photos):
                if photo.suffix.lower() not in RASTER:
                    continue
                try:
                    rgb = np.asarray(Image.open(photo).convert("RGB"), dtype=np.float32) / 255.0
                except Exception as exc:
                    diffs.append(f"{photo.name}: open {exc}")
                    continue
                stem = photo.stem
                run_case(args.probe, _grain, root, diffs, f"{stem}-a0.4", rgb, 0.4, None, None)
                run_case(args.probe, _grain, root, diffs, f"{stem}-s40-r70", rgb, 0.4, 40, 70)
    return print_total(diffs)


if __name__ == "__main__":
    raise SystemExit(main())
