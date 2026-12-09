"""Compare grade.py's uint8 tail with the edit-grade-output probe.

The desktop has no function for this. apply_grade (grade.py:184-185) and
_render_lightcraft (grade.py:1030-1031) both run:

    finished = np.nan_to_num(image, nan=0.0, posinf=1.0, neginf=0.0)
    Image.fromarray(np.clip(np.rint(finished * 255.0), 0, 255).astype(np.uint8), 'RGB')

This script checks those lines are still in grade.py, runs that expression,
and runs `fpk_probe edit-grade-output` on the same float image.
"""

from __future__ import annotations

import tempfile
from pathlib import Path

import numpy as np
from PIL import Image

from edit_compare_common import (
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

NAN_RGB = "finished = np.nan_to_num(rgb, nan=0.0, posinf=1.0, neginf=0.0)"
NAN_RENDERED = "finished = np.nan_to_num(rendered, nan=0.0, posinf=1.0, neginf=0.0)"
RETURN_U8 = (
    "return Image.fromarray(np.clip(np.rint(finished * 255.0), 0, 255).astype(np.uint8), 'RGB')"
)


def desktop_pixels(rgb: np.ndarray) -> np.ndarray:
    """grade.py:184-185. `rgb` stands in for either variable name."""
    finished = np.nan_to_num(rgb, nan=0.0, posinf=1.0, neginf=0.0)
    pixels = np.clip(np.rint(finished * 255.0), 0, 255).astype(np.uint8)
    if pixels.ndim != 3 or pixels.shape[2] != 3:
        raise RuntimeError(f"grade output wants HxWx3, got {pixels.shape}")
    via_pil = np.asarray(Image.fromarray(pixels, "RGB"))
    return via_pil


def check_source(diffs: list[str], desktop: Path) -> None:
    path = desktop / "photoCulling" / "services" / "cullGrade" / "editing" / "grade.py"
    if not path.is_file():
        diffs.append(f"grade.py missing at {path}")
        return
    lines = path.read_text(encoding="utf-8").splitlines()

    def at(number: int) -> str:
        if number < 1 or number > len(lines):
            return ""
        return lines[number - 1].strip()

    if at(184) != NAN_RGB or at(185) != RETURN_U8:
        diffs.append(f"grade.py:184-185 is not the ported tail ({at(184)!r} / {at(185)!r})")
    if at(1030) != NAN_RENDERED or at(1031) != RETURN_U8:
        diffs.append(
            f"grade.py:1030-1031 is not the ported tail ({at(1030)!r} / {at(1031)!r})"
        )


def run_case(diffs: list[str], probe, name: str, rgb: np.ndarray, tmp: Path) -> None:
    src = tmp / f"{name}.px"
    dst = tmp / f"{name}-out.px"
    write_px(src, np.ascontiguousarray(rgb))
    try:
        run_probe(probe, ["edit-grade-output", str(src), str(dst)])
    except RuntimeError as error:
        diffs.append(f"{name}: probe {error}, op: np.rint")
        return
    if not dst.is_file():
        diffs.append(f"{name}: probe wrote no px, op: np.rint")
        return
    phone = read_px(dst)
    desk = desktop_pixels(rgb)
    bare = np.clip(np.rint(np.nan_to_num(rgb, nan=0.0, posinf=1.0, neginf=0.0) * 255.0), 0, 255).astype(
        np.uint8
    )
    if not np.array_equal(desk, bare):
        diffs.append(f"{name}: Image.fromarray changed the uint8 bytes, op: np.rint")
    check_pixels(diffs, name, desk, phone, "np.rint")


def identity_image(dtype) -> np.ndarray:
    values = np.arange(256, dtype=dtype) / dtype(255.0)
    return np.stack([values, values, values], axis=-1).reshape(16, 16, 3)


def halfway_image(dtype) -> np.ndarray:
    """Every stored value is (n + 0.5) / 255, so the product sits on a rint tie."""
    levels = (np.arange(-16, 304, dtype=dtype) + dtype(0.5)) / dtype(255.0)
    flat = np.resize(levels, 20 * 16 * 3)
    return flat.reshape(20, 16, 3)


def specials_image(dtype) -> np.ndarray:
    values = np.array(
        [
            np.nan,
            np.inf,
            -np.inf,
            -0.0,
            0.0,
            1.0,
            1.7,
            -0.2,
            1.002,
            254.5 / 255.0,
            -0.5 / 255.0,
            0.5 / 255.0,
            1e20,
            -1e20,
            1.5,
            -2.0,
            255.5 / 255.0,
            2.5 / 255.0,
            0.499 / 255.0,
            0.501 / 255.0,
            1.5 / 255.0,
            4.5 / 255.0,
            -1.5 / 255.0,
            3.5 / 255.0,
        ],
        dtype=dtype,
    )
    return values.reshape(8, 1, 3)


def spread_image(dtype) -> np.ndarray:
    """Values off the .5 ties, so a truncate-toward-zero cast cannot match rint."""
    levels = np.linspace(dtype(-0.25), dtype(1.25), 48 * 32 * 3, dtype=dtype)
    return np.ascontiguousarray(levels).reshape(48, 32, 3)


def photo_float(path: Path) -> np.ndarray:
    image = Image.open(path).convert("RGB")
    return np.asarray(image, dtype=np.float32) / 255.0


def main() -> int:
    parser = make_parser("Compare grade.py uint8 output (np.rint of x*255) with edit-grade-output.")
    args = parser.parse_args()
    missing = require_probe(args.probe)
    if missing is not None:
        return missing
    desktop = setup_desktop(args.desktop)
    diffs: list[str] = []
    check_source(diffs, desktop)
    with tempfile.TemporaryDirectory(prefix="grade-output-") as directory:
        tmp = Path(directory)
        run_case(diffs, args.probe, "f32-identity", identity_image(np.float32), tmp)
        run_case(diffs, args.probe, "f64-identity", identity_image(np.float64), tmp)
        run_case(diffs, args.probe, "f32-halfway", halfway_image(np.float32), tmp)
        run_case(diffs, args.probe, "f64-halfway", halfway_image(np.float64), tmp)
        run_case(diffs, args.probe, "f32-specials", specials_image(np.float32), tmp)
        run_case(diffs, args.probe, "f64-specials", specials_image(np.float64), tmp)
        run_case(diffs, args.probe, "f32-spread", spread_image(np.float32), tmp)
        run_case(diffs, args.probe, "f64-spread", spread_image(np.float64), tmp)
        if args.photos:
            for photo in iter_photos(args.photos):
                try:
                    rgb = photo_float(photo)
                except Exception as error:
                    diffs.append(f"{photo.name}: Pillow RGB convert failed ({error}), op: np.rint")
                    continue
                run_case(diffs, args.probe, photo.stem, rgb, tmp)
    return print_total(diffs)


if __name__ == "__main__":
    raise SystemExit(main())
