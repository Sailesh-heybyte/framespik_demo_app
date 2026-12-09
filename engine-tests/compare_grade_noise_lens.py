"""Desktop grade.py noise reduction and lens corrections against edit-grade_noise_lens.

Paths with no OpenCV call and no np.power are bit-exact float32. A path that
blurs, remaps, resizes, dilates, runs Laplacian, or uses np.power is quantized
with the same `np.rint` `apply_grade` uses (`grade.py:184`) and judged with the
pixel rule. The op is named. `_fringe_scales` returns two Python floats, so
those use a relative tolerance of 1e-12.

Host run: **NOT RUN** until `fpk_probe` exists. This script does not invent a total.
"""

from __future__ import annotations

import struct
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
    same_f32,
    setup_desktop,
    write_px,
)

RASTER = {".jpg", ".jpeg", ".png", ".tif", ".tiff"}
PROBE = "edit-grade_noise_lens"
BLUR = "cv2.GaussianBlur ksize (0, 0) sigmaY 0 BORDER_DEFAULT"
REMAP = "cv2.remap INTER_LINEAR BORDER_REFLECT"
RESIZE = "cv2.resize INTER_AREA"
LAPLACIAN = "cv2.Laplacian ddepth CV_32F ksize 1 scale 1 delta 0 BORDER_DEFAULT"
DILATE = "cv2.dilate kernel ones uint8 anchor (-1,-1) iterations 1 BORDER_CONSTANT"
POWER = "np.power"


def quantize(image: np.ndarray) -> np.ndarray:
    """grade.py:184 `np.clip(np.rint(nan_to_num(x) * 255.0), 0, 255)`."""
    finished = np.nan_to_num(np.asarray(image), nan=0.0, posinf=1.0, neginf=0.0)
    return np.clip(np.rint(finished * 255.0), 0, 255).astype(np.uint8)


def num(value) -> str:
    return format(float(value), ".17g")


def ints(values) -> str:
    if values is None:
        return "-"
    return ",".join(str(int(v)) for v in values)


def scene(h: int, w: int, dtype=np.float32) -> np.ndarray:
    y = (np.arange(h, dtype=np.float64) / max(h - 1, 1))[:, None]
    x = (np.arange(w, dtype=np.float64) / max(w - 1, 1))[None, :]
    red = np.broadcast_to(y, (h, w))
    green = np.broadcast_to(x, (h, w))
    blue = 0.15 + 0.7 * red * (1.0 - green)
    rgb = np.stack([red, green, blue], axis=-1)
    rgb = np.ascontiguousarray(rgb.astype(dtype, copy=False))
    rgb[0, 0] = 0
    rgb[0, -1] = 1
    return rgb


def step_image(h: int, w: int) -> np.ndarray:
    rgb = np.full((h, w, 3), 0.25, np.float32)
    rgb[:, w // 2 :] = 0.8
    rgb[h // 3 : h // 2, w // 4 : w // 3] = (0.9, 0.2, 0.15)
    return np.ascontiguousarray(rgb)


def grids(h: int, w: int):
    yy, xx = np.meshgrid(np.arange(h, dtype=np.float32), np.arange(w, dtype=np.float32), indexing="ij")
    cy = (h - 1) / 2.0
    cx = (w - 1) / 2.0
    dx = (xx - np.float32(cx)) / np.float32(max(cx, 1.0))
    dy = (yy - np.float32(cy)) / np.float32(max(cy, 1.0))
    return xx, yy, cx, cy, dx, dy


def check_image(diffs: list[str], name: str, desk: np.ndarray, phone: np.ndarray, ops: list[str]) -> None:
    desk = np.asarray(desk)
    phone = np.asarray(phone)
    if desk.shape != phone.shape or desk.dtype != phone.dtype:
        diffs.append(f"{name}: shape/dtype {desk.shape} {desk.dtype} != {phone.shape} {phone.dtype}")
        return
    if desk.dtype == np.float32 and same_f32(desk, phone):
        return
    if desk.dtype == np.float64:
        check_f64(diffs, name, desk, phone)
        return
    if not ops:
        if desk.dtype == np.float32:
            check_f32(diffs, name, desk, phone)
        else:
            diffs.append(f"{name}: dtype {desk.dtype}")
        return
    check_pixels(diffs, name, quantize(desk), quantize(phone), "; ".join(ops))


def both_fail(diffs: list[str], name: str, desk_call, phone_call) -> None:
    desk_err = None
    try:
        desk_call()
    except Exception as exc:
        desk_err = type(exc).__name__
    phone_err = None
    try:
        phone_call()
    except RuntimeError as exc:
        phone_err = str(exc)
    if desk_err and phone_err:
        return
    if desk_err:
        diffs.append(f"{name}: desktop raised {desk_err}, probe returned")
    elif phone_err:
        diffs.append(f"{name}: probe failed ({phone_err}), desktop returned")
    else:
        diffs.append(f"{name}: both returned")


def run_probe_image(probe, args: list[str], out_path: Path) -> np.ndarray:
    run_probe(probe, args)
    return read_px(out_path)


def detail_ops(values, scale) -> list[str]:
    if not values or not scale:
        return []
    amount, _radius10, _detail, _mask, noise_luma, noise_color = values
    ops = []
    if noise_color or noise_luma or amount:
        ops.append(BLUR)
    if amount:
        ops.append(LAPLACIAN)
    return ops


def noise_ops(rgb, before, shape, detail, scale) -> list[str]:
    if not shape or not detail or not scale or before.shape != rgb.shape:
        return []
    luma_amount, colour_amount = detail[4] / 100.0, detail[5] / 100.0
    luma_detail, luma_contrast, colour_detail, colour_smooth = shape
    ops = []
    if luma_amount and ((luma_detail - 50) / 50.0 != 0.0 or luma_contrast):
        ops.append(BLUR)
    if colour_amount and ((colour_detail - 50) / 50.0 != 0.0 or (colour_smooth - 50) / 50.0 > 0.0):
        ops.append(BLUR)
    return ops


def lens_ops(rgb, flags, desk) -> list[str]:
    if not flags or (not flags[0] and not flags[1]):
        return []
    ops = []
    if flags[0] and not np.array_equal(desk, rgb):
        height, width = rgb.shape[:2]
        if min(1.0, 900.0 / float(max(height, width))) < 1.0:
            ops.append(RESIZE)
        ops.append(BLUR)
        ops.append(REMAP)
    if flags[1]:
        ops.append(REMAP)
    return ops


def manual_ops(values) -> list[str]:
    if not values:
        return []
    amount, _midpoint, purple, green = values
    ops = []
    if amount:
        ops.append(POWER)
    if purple or green:
        ops.append(DILATE)
    return ops


def run_detail(probe, fn, root, diffs, name, image, values, scale) -> None:
    in_path = root / f"{name}-in.px"
    out_path = root / f"{name}-out.px"
    write_px(in_path, image)
    desk = fn(image, values, scale)
    try:
        phone = run_probe_image(
            probe,
            [PROBE, "detail", str(in_path), ints(values), num(scale), str(out_path)],
            out_path,
        )
    except RuntimeError as exc:
        diffs.append(f"{name}: probe {exc}")
        return
    check_image(diffs, name, desk, phone, detail_ops(values, scale))


def run_noise(probe, fn, root, diffs, name, image, before, shape, detail, scale) -> None:
    in_path = root / f"{name}-in.px"
    before_path = root / f"{name}-before.px"
    out_path = root / f"{name}-out.px"
    write_px(in_path, image)
    write_px(before_path, before)
    desk = fn(image, before, shape, detail, scale)
    try:
        phone = run_probe_image(
            probe,
            [PROBE, "noise-refine", str(in_path), str(before_path), ints(shape), ints(detail), num(scale), str(out_path)],
            out_path,
        )
    except RuntimeError as exc:
        diffs.append(f"{name}: probe {exc}")
        return
    check_image(diffs, name, desk, phone, noise_ops(image, before, shape, detail, scale))


def run_lens(probe, fn, root, diffs, name, image, flags) -> None:
    in_path = root / f"{name}-in.px"
    out_path = root / f"{name}-out.px"
    write_px(in_path, image)
    desk = fn(image, flags)
    try:
        phone = run_probe_image(probe, [PROBE, "lens", str(in_path), ints(flags), str(out_path)], out_path)
    except RuntimeError as exc:
        diffs.append(f"{name}: probe {exc}")
        return
    check_image(diffs, name, desk, phone, lens_ops(image, flags, desk))


def run_manual(probe, fn, root, diffs, name, image, values) -> None:
    in_path = root / f"{name}-in.px"
    out_path = root / f"{name}-out.px"
    write_px(in_path, image)
    desk = fn(image, values)
    try:
        phone = run_probe_image(probe, [PROBE, "lens-manual", str(in_path), ints(values), str(out_path)], out_path)
    except RuntimeError as exc:
        diffs.append(f"{name}: probe {exc}")
        return
    check_image(diffs, name, desk, phone, manual_ops(values))


def parse_fringe(text: str):
    parts = text.split()
    if len(parts) != 2:
        raise RuntimeError(f"fringe stdout wants 2 hex words, got {text!r}")
    return [struct.unpack("<d", bytes.fromhex(part))[0] for part in parts]


def run_fringe(probe, fn, root, diffs, name, image) -> None:
    in_path = root / f"{name}-in.px"
    write_px(in_path, image)
    desk_err = None
    try:
        desk = fn(image)
    except Exception as exc:
        desk_err = type(exc).__name__
        desk = None
    phone_err = None
    try:
        phone = parse_fringe(run_probe(probe, [PROBE, "fringe", str(in_path)]))
    except RuntimeError as exc:
        phone_err = str(exc)
        phone = None
    if desk_err and phone_err:
        return
    if desk_err:
        diffs.append(f"{name}: desktop raised {desk_err}, probe returned")
        return
    if phone_err:
        diffs.append(f"{name}: probe {phone_err}")
        return
    check_f64(diffs, name, list(desk), phone)


def run_hue(probe, fn, root, diffs, name, hue, centre, half) -> None:
    in_path = root / f"{name}-in.px"
    out_path = root / f"{name}-out.px"
    write_px(in_path, hue)
    desk = fn(hue, centre, half)
    try:
        phone = run_probe_image(
            probe,
            [PROBE, "hue-band", str(in_path), num(centre), num(half), str(out_path)],
            out_path,
        )
    except RuntimeError as exc:
        diffs.append(f"{name}: probe {exc}")
        return
    check_image(diffs, name, desk, phone, [])


def run_sample(probe, fn, root, diffs, name, channel, map_x, map_y) -> None:
    in_path = root / f"{name}-in.px"
    x_path = root / f"{name}-x.px"
    y_path = root / f"{name}-y.px"
    out_path = root / f"{name}-out.px"
    write_px(in_path, channel)
    write_px(x_path, map_x)
    write_px(y_path, map_y)
    desk = fn(channel, map_x, map_y)
    try:
        phone = run_probe_image(probe, [PROBE, "sample", str(in_path), str(x_path), str(y_path), str(out_path)], out_path)
    except RuntimeError as exc:
        diffs.append(f"{name}: probe {exc}")
        return
    check_image(diffs, name, desk, phone, [REMAP])


def run_remap(probe, fn, root, diffs, name, image, xx, yy, cx, cy, dx, dy, red, green, blue) -> None:
    in_path = root / f"{name}-in.px"
    xx_path = root / f"{name}-xx.px"
    yy_path = root / f"{name}-yy.px"
    dx_path = root / f"{name}-dx.px"
    dy_path = root / f"{name}-dy.px"
    out_path = root / f"{name}-out.px"
    write_px(in_path, image)
    write_px(xx_path, xx)
    write_px(yy_path, yy)
    write_px(dx_path, dx)
    write_px(dy_path, dy)
    desk = fn(image, xx, yy, cx, cy, dx, dy, red, green, blue)
    try:
        phone = run_probe_image(
            probe,
            [
                PROBE,
                "remap-scale",
                str(in_path),
                str(xx_path),
                str(yy_path),
                num(cx),
                num(cy),
                str(dx_path),
                str(dy_path),
                num(red),
                num(green),
                num(blue),
                str(out_path),
            ],
            out_path,
        )
    except RuntimeError as exc:
        diffs.append(f"{name}: probe {exc}")
        return
    check_image(diffs, name, desk, phone, [REMAP])


def fringe_picture():
    """test_edit_looks.py test_remove_chromatic_aberration, the fringed frame."""
    import cv2

    rng = np.random.default_rng(3)
    grey = cv2.GaussianBlur(rng.random((400, 600)).astype(np.float32), (0, 0), 1.2)
    grey = (grey - grey.min()) / (grey.max() - grey.min())
    clean = np.repeat(grey[..., None], 3, axis=2)
    yy, xx = np.meshgrid(np.arange(400, dtype=np.float32), np.arange(600, dtype=np.float32), indexing="ij")
    cy, cx = 199.5, 299.5
    fringed = clean.copy()
    fringed[..., 0] = cv2.remap(
        grey,
        cx + (xx - cx) / 1.0015,
        cy + (yy - cy) / 1.0015,
        cv2.INTER_LINEAR,
        borderMode=cv2.BORDER_REFLECT,
    )
    return np.ascontiguousarray(clean), np.ascontiguousarray(fringed)


def defringe_picture() -> np.ndarray:
    pixels = np.full((120, 200, 3), 30, dtype=np.uint8)
    pixels[:, 100:] = 245
    pixels[:60, 96:100] = (150, 60, 200)
    pixels[60:, 96:100] = (70, 170, 70)
    pixels[20:60, 20:60] = (150, 60, 200)
    return np.ascontiguousarray(pixels.astype(np.float32) / 255.0)


def main() -> int:
    args = make_parser("grade.py noise reduction and lens corrections against edit-grade_noise_lens").parse_args()
    missing = require_probe(args.probe)
    if missing is not None:
        return missing
    setup_desktop(args.desktop)
    from photoCulling.services.cullGrade.editing.grade import (
        _detail,
        _fringe_scales,
        _hue_band,
        _lens,
        _lens_manual,
        _noise_refine,
        _remap_scale,
        _sample,
    )

    diffs: list[str] = []
    base = scene(12, 16)
    edged = step_image(48, 64)
    wide = scene(72, 96)
    with tempfile.TemporaryDirectory(prefix="fpk-grade-noise-lens-") as tmp:
        root = Path(tmp)
        run_detail(args.probe, _detail, root, diffs, "detail-none", base, None, 1.0)
        run_detail(args.probe, _detail, root, diffs, "detail-scale0", base, [40, 10, 80, 0, 0, 0], 0.0)
        run_detail(args.probe, _detail, root, diffs, "detail-scale-neg0", base, [40, 10, 80, 0, 0, 0], -0.0)
        run_detail(args.probe, _detail, root, diffs, "detail-zeros", base, [0, 0, 0, 0, 0, 0], 1.0)
        run_detail(
            args.probe,
            _detail,
            root,
            diffs,
            "detail-uint8-zeros",
            np.arange(4 * 5 * 3, dtype=np.uint8).reshape(4, 5, 3),
            [0, 0, 0, 0, 0, 0],
            1.0,
        )
        run_detail(args.probe, _detail, root, diffs, "detail-color", edged, [0, 0, 0, 0, 0, 40], 1.0)
        run_detail(args.probe, _detail, root, diffs, "detail-luma", edged, [0, 0, 0, 0, 30, 0], 0.5)
        run_detail(args.probe, _detail, root, diffs, "detail-sharpen", edged, [40, 10, 80, 0, 0, 0], 1.0)
        run_detail(args.probe, _detail, root, diffs, "detail-mask", edged, [40, 10, 80, 50, 0, 0], 1.0)
        run_detail(args.probe, _detail, root, diffs, "detail-all", wide, [22, 25, 60, 20, 35, 40], 0.75)
        both_fail(
            diffs,
            "detail-short",
            lambda: _detail(base, [1, 2], 1.0),
            lambda: run_probe(args.probe, [PROBE, "detail", str(root / "detail-none-in.px"), "1,2", "1", str(root / "detail-short-out.px")]),
        )

        before = scene(12, 16)
        before = np.ascontiguousarray(np.clip(before * 0.9 + 0.05, 0, 1).astype(np.float32))
        changed = np.ascontiguousarray(np.clip(before * 0.85 + 0.02, 0, 1).astype(np.float32))
        run_noise(args.probe, _noise_refine, root, diffs, "nr-none", changed, before, None, [0, 0, 0, 0, 40, 0], 1.0)
        run_noise(args.probe, _noise_refine, root, diffs, "nr-scale0", changed, before, [80, 20, 70, 60], [0, 0, 0, 0, 40, 40], 0.0)
        run_noise(
            args.probe,
            _noise_refine,
            root,
            diffs,
            "nr-mismatch",
            changed,
            scene(10, 16),
            [80, 20, 70, 60],
            [0, 0, 0, 0, 40, 40],
            1.0,
        )
        run_noise(
            args.probe,
            _noise_refine,
            root,
            diffs,
            "nr-zero-amounts",
            changed,
            before,
            [80, 40, 20, 90],
            [0, 0, 0, 0, 0, 0],
            1.0,
        )
        run_noise(
            args.probe,
            _noise_refine,
            root,
            diffs,
            "nr-luma-detail",
            changed,
            before,
            [80, 0, 50, 50],
            [0, 0, 0, 0, 40, 0],
            1.0,
        )
        run_noise(
            args.probe,
            _noise_refine,
            root,
            diffs,
            "nr-luma-smooth",
            changed,
            before,
            [20, 30, 50, 50],
            [0, 0, 0, 0, 40, 0],
            1.0,
        )
        run_noise(
            args.probe,
            _noise_refine,
            root,
            diffs,
            "nr-colour",
            changed,
            before,
            [50, 0, 80, 70],
            [0, 0, 0, 0, 0, 50],
            0.5,
        )
        both_fail(
            diffs,
            "nr-short",
            lambda: _noise_refine(changed, before, [1], [0, 0, 0, 0, 0, 0], 1.0),
            lambda: run_probe(
                args.probe,
                [PROBE, "noise-refine", str(root / "nr-none-in.px"), str(root / "nr-none-before.px"), "1", "0,0,0,0,0,0", "1", str(root / "nr-short-out.px")],
            ),
        )

        run_lens(args.probe, _lens, root, diffs, "lens-none", wide, None)
        run_lens(args.probe, _lens, root, diffs, "lens-off", wide, [0, 0])
        run_lens(args.probe, _lens, root, diffs, "lens-ca-small", base, [1, 0])
        run_lens(args.probe, _lens, root, diffs, "lens-profile", edged, [0, 1])
        run_lens(args.probe, _lens, root, diffs, "lens-both", wide, [1, 1])
        empty = np.zeros((0, 4, 3), np.float32)
        write_px(root / "lens-empty-in.px", empty)
        both_fail(
            diffs,
            "lens-empty-profile",
            lambda: _lens(empty, [0, 1]),
            lambda: run_probe(args.probe, [PROBE, "lens", str(root / "lens-empty-in.px"), "0,1", str(root / "lens-empty-out.px")]),
        )

        flat = np.full((48, 64, 3), 0.47, np.float32)
        flat[0, 0] = 1.2
        run_manual(args.probe, _lens_manual, root, diffs, "manual-none", flat, None)
        run_manual(args.probe, _lens_manual, root, diffs, "manual-rest", np.clip(flat, 0, 1), [0, 50, 0, 0])
        run_manual(args.probe, _lens_manual, root, diffs, "manual-clip", flat, [0, 50, 0, 0])
        run_manual(args.probe, _lens_manual, root, diffs, "manual-vignette", scene(80, 120), [60, 40, 0, 0])
        run_manual(args.probe, _lens_manual, root, diffs, "manual-vignette-neg", scene(80, 120), [-60, 70, 0, 0])
        fringe_px = defringe_picture()
        run_manual(args.probe, _lens_manual, root, diffs, "manual-defringe", fringe_px, [0, 50, 20, 20])
        run_manual(args.probe, _lens_manual, root, diffs, "manual-both", fringe_px, [40, 40, 10, 10])

        run_fringe(args.probe, _fringe_scales, root, diffs, "fringe-small", base)
        run_fringe(args.probe, _fringe_scales, root, diffs, "fringe-row0", np.zeros((0, 10, 3), np.float32))
        both_fail(
            diffs,
            "fringe-zero",
            lambda: _fringe_scales(np.zeros((0, 0, 3), np.float32)),
            lambda: run_probe(args.probe, [PROBE, "fringe", str(_write_zero(root))]),
        )
        clean, fringed = fringe_picture()
        run_fringe(args.probe, _fringe_scales, root, diffs, "fringe-clean", clean)
        run_fringe(args.probe, _fringe_scales, root, diffs, "fringe-shifted", fringed)
        run_lens(args.probe, _lens, root, diffs, "lens-ca-clean", clean, [1, 0])
        run_lens(args.probe, _lens, root, diffs, "lens-ca-shifted", fringed, [1, 0])

        hue = np.array([[0, 285, 125, 360, 40, -10], [180, 90, 300, 45, 240, 15]], np.float32)
        run_hue(args.probe, _hue_band, root, diffs, "hue-purple", hue, 285.0, 45.0)
        run_hue(args.probe, _hue_band, root, diffs, "hue-green", hue, 125.0, 40.0)

        xx, yy, cx, cy, dx, dy = grids(8, 9)
        channel = scene(8, 9)[..., 1]
        run_sample(args.probe, _sample, root, diffs, "sample-identity", channel, xx, yy)
        run_sample(args.probe, _sample, root, diffs, "sample-shift", channel, xx + np.float32(0.35), yy - np.float32(0.2))
        run_sample(args.probe, _sample, root, diffs, "sample-rgb", scene(8, 9), xx, yy)
        run_remap(args.probe, _remap_scale, root, diffs, "remap-identity", scene(8, 9), xx, yy, cx, cy, dx, dy, 1.0, 1.0, 1.0)
        run_remap(
            args.probe,
            _remap_scale,
            root,
            diffs,
            "remap-scales",
            scene(8, 9),
            xx,
            yy,
            cx,
            cy,
            np.zeros_like(dx),
            np.zeros_like(dy),
            1.002,
            1.0,
            0.998,
        )

        if args.photos:
            from PIL import Image

            for photo in iter_photos(args.photos):
                if photo.suffix.lower() not in RASTER:
                    print(f"{photo.name}: skipped (not a raster)")
                    continue
                try:
                    rgb = np.ascontiguousarray(np.asarray(Image.open(photo).convert("RGB"), dtype=np.float32) / 255.0)
                except Exception as exc:
                    print(f"{photo.name}: open failed ({exc})")
                    continue
                stem = photo.stem
                run_detail(args.probe, _detail, root, diffs, f"{stem}-detail", rgb, [20, 10, 50, 0, 25, 25], 1.0)
                run_noise(
                    args.probe,
                    _noise_refine,
                    root,
                    diffs,
                    f"{stem}-nr",
                    rgb,
                    rgb,
                    [60, 20, 40, 70],
                    [0, 0, 0, 0, 25, 25],
                    1.0,
                )
                run_lens(args.probe, _lens, root, diffs, f"{stem}-lens", rgb, [1, 0])
                run_manual(args.probe, _lens_manual, root, diffs, f"{stem}-manual", rgb, [30, 50, 10, 10])
                run_fringe(args.probe, _fringe_scales, root, diffs, f"{stem}-fringe", rgb)
    return print_total(diffs)


def _write_zero(root: Path) -> Path:
    path = root / "fringe-zero-in.px"
    write_px(path, np.zeros((0, 0, 3), np.float32))
    return path


if __name__ == "__main__":
    raise SystemExit(main())
