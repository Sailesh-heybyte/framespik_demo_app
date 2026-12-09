"""Desktop local_ops.detail and grain_soften against the edit-local_detail probe.

Float32 images are bit-exact. Float64 images use relative 1e-12. uint8 images
use the pixel rule. The scalar lines are float64 (1e-12). detail's pixels are
denoise then sharpen. grain_soften's pixels, when sigma > 0.05, are
cv2.GaussianBlur.
"""

from __future__ import annotations

import math
import struct
import tempfile
from pathlib import Path

import numpy as np

from edit_compare_common import (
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


def f64hex(value) -> str:
    return struct.pack("<d", float(value)).hex()


def f64s(values) -> str:
    return "".join(f64hex(value) for value in values)


def parse_probe(text: str) -> dict:
    out = {"skip": False}
    for line in text.splitlines():
        if line == "skip":
            out["skip"] = True
            continue
        key, hex_text = line.split()
        out[key] = struct.unpack("<d", bytes.fromhex(hex_text))[0]
    return out


def check_scalar(diffs: list[str], name: str, desk, phone) -> None:
    if isinstance(desk, float) and isinstance(phone, float) and math.isnan(desk) and math.isnan(phone):
        return
    check_f64(diffs, name, desk, phone)


def check_image(diffs: list[str], name: str, desk, phone, op: str) -> None:
    if desk.shape != phone.shape:
        diffs.append(f"{name}: shape {desk.shape} != {phone.shape}, op: {op}")
        return
    if desk.dtype != phone.dtype:
        diffs.append(f"{name}: dtype {desk.dtype} != {phone.dtype}, op: {op}")
        return
    if desk.dtype == np.uint8:
        check_pixels(diffs, name, desk, phone, op)
        return
    if desk.dtype == np.float32:
        left = np.ascontiguousarray(desk)
        right = np.ascontiguousarray(phone)
        if left.tobytes() != right.tobytes():
            diffs.append(f"{name}: float32 bits differ, op: {op}")
        return
    before = len(diffs)
    check_f64(diffs, name, desk, phone)
    if len(diffs) > before:
        diffs[-1] += f", op: {op}"


def pattern(height: int, width: int, dtype) -> np.ndarray:
    yy, xx = np.mgrid[0:height, 0:width]
    rgb = np.stack(
        (
            (xx * 17 + yy * 3) % 251,
            (xx * 5 + yy * 13) % 251,
            (xx * 11 + 40) % 251,
        ),
        axis=-1,
    )
    return (rgb.astype(np.float64) / 251.0).astype(dtype)


def main() -> int:
    parser = make_parser("Compare local_ops.detail and grain_soften with the edit-local_detail probe.")
    parser.add_argument("--edit-data", type=Path, help="edit-data.bin so C++ tuning() loads local_tuning.json")
    args = parser.parse_args()
    missing = require_probe(args.probe)
    if missing is not None:
        return missing
    setup_desktop(args.desktop)
    from photoCulling.services.cullGrade.editing.local_ops import detail, grain_soften, tuning

    diffs: list[str] = []
    blob = [str(args.edit_data)] if args.edit_data else []
    if args.edit_data is None:
        print("tuning(): pass --edit-data so params=None and detail use the desktop local_tuning.json; without it C++ tuning() stays on DEFAULTS")
    grain = tuning()["grain"]
    file_points = [float(value) for value in grain["soften_points"]]
    file_sigmas = [float(value) for value in grain["soften_sigma"]]
    default_points = [25.0, 37.0, 75.0]
    default_sigmas = [0.0, 0.4, 1.6]

    with tempfile.TemporaryDirectory(prefix="fpk-local-detail-") as tmp:
        root = Path(tmp)
        images = {
            "rgb32": pattern(12, 9, np.float32),
            "rgb64": pattern(8, 6, np.float64),
            "gray32": pattern(7, 5, np.float32)[..., 0],
            "u8": np.arange(48, dtype=np.uint8).reshape(6, 8),
            "wide32": (pattern(5, 4, np.float32) * 1.7 - 0.2).astype(np.float32),
        }
        if args.photos:
            from PIL import Image

            for photo in iter_photos(args.photos):
                if photo.suffix.lower() not in {".jpg", ".jpeg", ".png", ".tif", ".tiff"}:
                    continue
                loaded = np.asarray(Image.open(photo).convert("RGB"), dtype=np.float32) / 255.0
                images[photo.name] = np.ascontiguousarray(loaded[:32, :32])
                if len(images) >= 8:
                    break

        def run_detail(name: str, image: np.ndarray, values, scale: float, ratio: float) -> None:
            src = root / f"{name}-in.px"
            dst = root / f"{name}-out.px"
            write_px(src, image)
            values_arg = "none" if values is None else ("empty" if len(values) == 0 else ",".join(str(int(v)) for v in values))
            try:
                text = run_probe(
                    args.probe,
                    ["edit-local_detail", "detail", str(src), str(dst), f64hex(scale), f64hex(ratio), values_arg, *blob],
                )
            except RuntimeError as exc:
                try:
                    detail(image, values, scale, ratio)
                except Exception:
                    return
                diffs.append(f"{name}: probe raised, desktop did not ({exc})")
                return
            try:
                desk = detail(image, values, scale, ratio)
            except Exception as exc:
                diffs.append(f"{name}: desktop raised, probe did not ({exc})")
                return
            phone = read_px(dst)
            reported = parse_probe(text)
            skip = not values or not scale
            if skip != reported["skip"]:
                diffs.append(f"{name}: skip {skip} != {reported['skip']}")
            if not skip:
                amount, radius10, _detail_amount, _masking, noise_luma, noise_color = values
                check_scalar(diffs, f"{name} luma", noise_luma * scale, reported["luma"])
                check_scalar(diffs, f"{name} color", noise_color * scale, reported["color"])
                check_scalar(diffs, f"{name} radius", max(0.5, min(3.0, radius10 / 10.0)), reported["radius"])
                check_scalar(diffs, f"{name} sharp", amount * scale, reported["sharp"])
            check_image(diffs, name, np.asarray(desk), phone, "denoise+sharpen")

        def run_grain(name: str, image: np.ndarray, amount: float, size: float, ratio: float, points, sigmas) -> None:
            src = root / f"{name}-in.px"
            dst = root / f"{name}-out.px"
            write_px(src, image)
            params = None
            knot_args: list[str] = []
            if points is not None:
                params = {"soften_points": list(points), "soften_sigma": list(sigmas)}
                knot_args = [f64s(points), f64s(sigmas)]
            try:
                text = run_probe(
                    args.probe,
                    [
                        "edit-local_detail",
                        "grain-soften",
                        str(src),
                        str(dst),
                        f64hex(amount),
                        f64hex(size),
                        f64hex(ratio),
                        *knot_args,
                        *blob,
                    ],
                )
            except RuntimeError as exc:
                try:
                    grain_soften(image, amount, size, ratio, params)
                except Exception:
                    return
                diffs.append(f"{name}: probe raised, desktop did not ({exc})")
                return
            try:
                desk = grain_soften(image, amount, size, ratio, params)
            except Exception as exc:
                diffs.append(f"{name}: desktop raised, probe did not ({exc})")
                return
            phone = read_px(dst)
            reported = parse_probe(text)
            if amount <= 0:
                if not reported["skip"]:
                    diffs.append(f"{name}: expected skip")
            else:
                sigma = float(np.interp(size, points if points is not None else file_points, sigmas if sigmas is not None else file_sigmas)) * ratio
                # params None: desktop reads tuning()['grain'] (the file). The probe reads C++ tuning().
                label = f"{name} sigma" if points is not None else f"{name} sigma tuning()"
                if "sigma" not in reported:
                    diffs.append(f"{name}: missing sigma")
                else:
                    check_scalar(diffs, label, sigma, reported["sigma"])
            blurred = amount > 0 and "sigma" in reported and reported["sigma"] > 0.05
            check_image(diffs, name, np.asarray(desk), phone, "cv2.GaussianBlur" if blurred else "grain_soften")

        rgb = images["rgb32"]
        run_detail("detail-none", rgb, None, 1.0, 1.0)
        run_detail("detail-empty", rgb, [], 1.0, 1.0)
        run_detail("detail-scale0", rgb, [40, 15, 50, 20, 10, 12], 0.0, 1.0)
        run_detail("detail-neg0", rgb, [40, 15, 50, 20, 10, 12], -0.0, 1.0)
        run_detail("detail-full", rgb, [40, 15, 80, 25, 30, 20], 1.0, 1.0)
        run_detail("detail-half", rgb, [40, 15, 80, 25, 30, 20], 0.5, 0.25)
        run_detail("detail-tenth", rgb, [25, 8, 40, 0, 15, 0], 0.1, 1.0)
        run_detail("detail-radius0", rgb, [50, 0, 0, 0, 0, 0], 1.0, 1.0)
        run_detail("detail-radius100", rgb, [50, 100, 100, 100, 0, 0], 1.0, 1.0)
        run_detail("detail-noise", rgb, [0, 10, 0, 0, 40, 60], 1.0, 1.0)
        run_detail("detail-f64", images["rgb64"], [40, 15, 25, 10, 5, 8], 1.0, 1.0)
        run_detail("detail-wide", images["wide32"], [70, 20, 50, 40, 10, 10], 1.0, 0.5)
        for name, image in images.items():
            if name in {"rgb32", "rgb64", "wide32"}:
                continue
            if image.dtype == np.uint8 or image.ndim != 3:
                continue
            run_detail(f"detail-photo-{name}", image, [35, 12, 60, 15, 20, 25], 1.0, 1.0)

        for label, values in (("short", [1, 2, 3]), ("long", [1, 2, 3, 4, 5, 6, 7])):
            src = root / f"detail-{label}-in.px"
            dst = root / f"detail-{label}-out.px"
            write_px(src, rgb)
            desk_threw = False
            try:
                detail(rgb, values, 1.0, 1.0)
            except ValueError:
                desk_threw = True
            probe_threw = False
            try:
                run_probe(
                    args.probe,
                    ["edit-local_detail", "detail", str(src), str(dst), f64hex(1.0), f64hex(1.0), ",".join(map(str, values))],
                )
            except RuntimeError:
                probe_threw = True
            if desk_threw != probe_threw:
                diffs.append(f"detail-{label}: throw desktop {desk_threw} probe {probe_threw}")

        cases = [
            ("skip-zero", 0.0, 37.0, 1.0, file_points, file_sigmas),
            ("skip-neg", -1.0, 75.0, 1.0, file_points, file_sigmas),
            ("skip-neg0", -0.0, 75.0, 1.0, file_points, file_sigmas),
            ("size25", 40.0, 25.0, 1.0, file_points, file_sigmas),
            ("size26", 40.0, 26.0, 1.0, file_points, file_sigmas),
            ("size27", 40.0, 27.0, 1.0, file_points, file_sigmas),
            ("size37", 40.0, 37.0, 1.0, file_points, file_sigmas),
            ("size50", 40.0, 50.0, 1.0, file_points, file_sigmas),
            ("size75", 100.0, 75.0, 1.0, file_points, file_sigmas),
            ("size10", 40.0, 10.0, 1.0, file_points, file_sigmas),
            ("size100", 40.0, 100.0, 1.0, file_points, file_sigmas),
            ("ratio-quarter", 40.0, 37.0, 0.25, file_points, file_sigmas),
            ("ratio0", 40.0, 75.0, 0.0, file_points, file_sigmas),
            ("defaults-26.5", 40.0, 26.5, 1.0, default_points, default_sigmas),
            ("one-knot", 10.0, 0.0, 1.0, [0.0], [1.2]),
            ("two-knot", 10.0, 0.3, 0.5, [0.0, 1.0], [0.0, 2.0]),
            ("five-knot", 10.0, 2.5, 1.0, [0.0, 1.0, 2.0, 4.0, 8.0], [0.0, 0.02, 0.2, 0.9, 1.5]),
            ("dup-knot", 10.0, 1.0, 1.0, [0.0, 1.0, 1.0, 3.0], [0.2, 0.4, 0.4, 1.1]),
            ("nan-size", 10.0, float("nan"), 1.0, file_points, file_sigmas),
            ("inf-size", 10.0, float("inf"), 1.0, file_points, file_sigmas),
        ]
        for label, amount, size, ratio, points, sigmas in cases:
            run_grain(f"grain-{label}", rgb, amount, size, ratio, points, sigmas)
        run_grain("grain-f64", images["rgb64"], 40.0, 50.0, 1.0, file_points, file_sigmas)
        run_grain("grain-gray", images["gray32"], 40.0, 37.0, 1.0, file_points, file_sigmas)
        run_grain("grain-u8", images["u8"], 20.0, 75.0, 1.0, file_points, file_sigmas)
        run_grain("grain-wide", images["wide32"], 40.0, 60.0, 0.5, file_points, file_sigmas)
        run_grain("grain-tuning", rgb, 40.0, 50.0, 1.0, None, None)
        for name, image in images.items():
            if not name.endswith((".jpg", ".jpeg", ".png", ".tif", ".tiff")) and not name.lower().endswith(
                (".jpg", ".jpeg", ".png", ".tif", ".tiff")
            ):
                if "." not in name:
                    continue
            run_grain(f"grain-photo-{name}", image, 55.0, 40.0, 1.0, file_points, file_sigmas)

    return print_total(diffs)


if __name__ == "__main__":
    raise SystemExit(main())
