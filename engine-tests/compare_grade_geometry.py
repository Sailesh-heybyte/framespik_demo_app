"""Desktop grade.py geometry and post-crop vignette against edit-grade_geometry.

Float32 warp results are bit-exact. The vignette's radius is divided by
np.sqrt(2.0), so a non-zero amount is float64 and uses a relative tolerance of
1e-12. Pillow rotate output is uint8: identical, or ±1 on fewer than 0.1% of
pixels with the op named. A difference of 2 or more fails.

  python engine-tests/compare_grade_geometry.py --desktop desktop-503/resources/django --probe <fpk_probe>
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
    setup_desktop,
    write_px,
)


def load_grade():
    try:
        from photoCulling.services.cullGrade.editing import grade as grade_mod
    except ImportError:
        from services.cullGrade.editing import grade as grade_mod
    return grade_mod


def u8_image(height: int, width: int) -> np.ndarray:
    y, x = np.mgrid[0:height, 0:width]
    red = ((x * 17 + y * 3) % 251).astype(np.uint8)
    green = ((x * 5 + y * 13) % 241).astype(np.uint8)
    blue = ((x * 7 + y * 11 + 9) % 233).astype(np.uint8)
    image = np.stack([red, green, blue], axis=-1)
    image[0, 0] = (0, 0, 0)
    image[-1, -1] = (255, 255, 255)
    image[0, -1] = (255, 0, 128)
    return image


def f32_image(height: int, width: int) -> np.ndarray:
    return u8_image(height, width).astype(np.float32) / np.float32(255.0)


def spec_token(spec: dict) -> str:
    parts = []
    if "orient" in spec:
        parts.append(f"orient={spec['orient'][0]},{spec['orient'][1]}")
    if spec.get("uncut"):
        parts.append("uncut=1")
    if "crop" in spec:
        parts.append("crop=" + ",".join(str(value) for value in spec["crop"]))
    if "persp" in spec:
        parts.append("persp=" + ",".join(str(value) for value in spec["persp"]))
    if "fx" in spec:
        parts.append("fx=" + ",".join(str(value) for value in spec["fx"]))
    return ";".join(parts) if parts else "none"


def parse_box(text: str):
    text = text.strip()
    if text == "none":
        return None
    parts = [int(part) for part in text.split()]
    if len(parts) != 4:
        raise RuntimeError(f"frame {text!r}")
    return tuple(parts)


def check_box(diffs: list[str], name: str, desk, phone) -> None:
    if desk != phone:
        diffs.append(f"{name}: {desk} != {phone}")


def check_image(diffs: list[str], name: str, desk, phone, op: str) -> None:
    desk = np.asarray(desk)
    phone = np.asarray(phone)
    label = f"{name} [{op}]"
    if desk.shape != phone.shape:
        diffs.append(f"{label}: shape {desk.shape} != {phone.shape}")
        return
    if desk.dtype == np.uint8 and phone.dtype == np.uint8:
        check_pixels(diffs, label, desk, phone, op)
        return
    if desk.dtype == np.float32 and phone.dtype == np.float32:
        check_f32(diffs, label, desk, phone)
        return
    if desk.dtype == np.float64 and phone.dtype == np.float64:
        check_f64(diffs, label, desk, phone)
        return
    diffs.append(f"{label}: dtype {desk.dtype} != {phone.dtype}")


def probe_image(probe, work: Path, name: str, image: np.ndarray, tail: list[str]):
    """tail is everything after the op name, with in and out inserted at the front of the file args.

    Callers pass the op and the arguments that follow the output path.
    """
    src = work / f"{name}-in.px"
    dst = work / f"{name}-out.px"
    write_px(src, image)
    text = run_probe(probe, ["edit-grade_geometry", *tail[:1], str(src), str(dst), *tail[1:]])
    return text, read_px(dst)


def main() -> int:
    parser = make_parser("grade.py crop, rotate, perspective and post-crop vignette")
    args = parser.parse_args()
    setup_desktop(args.desktop)
    missing = require_probe(args.probe)
    if missing is not None:
        return missing
    grade = load_grade()
    diffs: list[str] = []
    with tempfile.TemporaryDirectory(prefix="fpk-grade-geometry-") as tmp:
        work = Path(tmp)
        check_boxes(grade, args.probe, diffs)
        check_shapes(grade, args.probe, diffs)
        check_frames(grade, args.probe, work, diffs)
        check_orient(grade, args.probe, work, diffs)
        check_crops(grade, args.probe, work, diffs)
        check_geometry(grade, args.probe, work, diffs)
        check_vignette(grade, args.probe, work, diffs)
    return print_total(diffs)


def check_boxes(grade, probe, diffs: list[str]) -> None:
    cases = [
        ("half-even-2.5", 5, 8, [500, 0, 1000, 1000, 0]),
        ("half-even-1.5", 3, 4, [500, 500, 1000, 1000, 0]),
        ("half-even-3.5", 7, 9, [500, 0, 1000, 500, 0]),
        ("full", 40, 30, [0, 0, 1000, 1000, 125]),
        ("thin", 1000, 1000, [0, 0, 1, 1000, 0]),
        ("inset", 100, 80, [100, 200, 900, 800, 250]),
        ("negative-angle", 64, 48, [50, 50, 950, 900, -125]),
    ]
    for name, width, height, crop in cases:
        desk = grade._crop_box(crop, width, height)
        text = run_probe(
            probe,
            ["edit-grade_geometry", "crop-box", str(width), str(height), *(str(value) for value in crop)],
        )
        check_box(diffs, f"crop-box {name}", desk, parse_box(text))


def hex_f64(hex_word: str) -> float:
    import struct

    return struct.unpack("<d", bytes.fromhex(hex_word))[0]


def check_shapes(grade, probe, diffs: list[str]) -> None:
    cases = [("default", {}), ("fx", {"fx": [40, -15, 20, 80, 25, 60]})]
    for name, spec in cases:
        desk = grade._vignette_shape(spec)
        tail = [str(value) for value in spec["fx"]] if spec.get("fx") else ["none"]
        text = run_probe(probe, ["edit-grade_geometry", "vignette-shape", *tail]).split()
        keys = ("midpoint", "roundness", "feather", "highlights")
        if len(text) != 4:
            diffs.append(f"vignette-shape {name}: {text}")
            continue
        for key, hex_word in zip(keys, text):
            if float64_bits(desk[key]) != hex_word:
                check_f64(diffs, f"vignette-shape {name} {key}", desk[key], hex_f64(hex_word))


def check_frames(grade, probe, work: Path, diffs: list[str]) -> None:
    image = f32_image(12, 15)
    cases = [("none", {}), ("inset", {"crop": [100, 50, 900, 800, 0]}), ("full", {"crop": [0, 0, 1000, 1000, 10]})]
    for name, spec in cases:
        desk = grade._vignette_frame(spec, image)
        tail = ["none"] if "crop" not in spec else [str(value) for value in spec["crop"]]
        src = work / f"frame-{name}-in.px"
        write_px(src, image)
        text = run_probe(probe, ["edit-grade_geometry", "vignette-frame", str(src), *tail])
        check_box(diffs, f"vignette-frame {name}", desk, parse_box(text))


def check_orient(grade, probe, work: Path, diffs: list[str]) -> None:
    from PIL import Image

    image = u8_image(9, 13)
    cases = [(None, "none"), ([0, 0], "0 0"), ([90, 0], "90 0"), ([180, 1], "180 1"), ([270, 0], "270 0"), ([45, 1], "45 1")]
    for orient, token in cases:
        desk = np.asarray(grade.apply_orientation(Image.fromarray(image, "RGB"), orient))
        tail = ["none"] if orient is None else token.split()
        _text, phone = probe_image(probe, work, f"orient-{token.replace(' ', '-')}", image, ["orient", *tail])
        check_image(diffs, f"orient {token}", desk, phone, "Image.transpose")


def check_crops(grade, probe, work: Path, diffs: list[str]) -> None:
    from PIL import Image

    picture = u8_image(8, 11)
    square = u8_image(8, 8)
    cases = [
        ("none", picture, None, "Image.crop"),
        ("cut", picture, [100, 80, 900, 850, 0], "Image.crop"),
        ("angle", picture, [50, 40, 950, 900, 125], "Image.rotate BICUBIC"),
        ("negative", picture, [0, 0, 1000, 1000, -250], "Image.rotate BICUBIC"),
        ("turn-180", picture, [100, 100, 900, 900, 18000], "Image.rotate BICUBIC"),
        ("square-90", square, [0, 0, 1000, 1000, 9000], "Image.rotate BICUBIC"),
        ("nonsquare-90", picture, [0, 0, 1000, 1000, 9000], "Image.rotate BICUBIC"),
    ]
    for name, image, crop, op in cases:
        desk = np.asarray(grade.apply_crop(Image.fromarray(image, "RGB"), crop))
        tail = ["none"] if crop is None else [str(value) for value in crop]
        _text, phone = probe_image(probe, work, f"crop-{name}", image, ["apply-crop", *tail])
        check_image(diffs, f"apply-crop {name}", desk, phone, op)
    spec = {"orient": [90, 1], "crop": [80, 60, 920, 880, 75]}
    desk = np.asarray(grade._geometry_image(Image.fromarray(picture, "RGB"), spec))
    _text, phone = probe_image(probe, work, "geometry-image", picture, ["geometry-image", spec_token(spec)])
    check_image(diffs, "geometry-image", desk, phone, "Image.rotate BICUBIC")
    uncut = {"orient": [270, 0], "uncut": True, "crop": [100, 100, 800, 800, 200]}
    desk = np.asarray(grade._geometry_image(Image.fromarray(picture, "RGB"), uncut))
    _text, phone = probe_image(probe, work, "geometry-image-uncut", picture, ["geometry-image", spec_token(uncut)])
    check_image(diffs, "geometry-image uncut", desk, phone, "Image.transpose")


def check_geometry(grade, probe, work: Path, diffs: list[str]) -> None:
    image = f32_image(18, 24)
    wide = f32_image(12, 20)
    cases = [
        ("identity", image, {}, "np.rot90"),
        ("flip-90", image, {"orient": [90, 1]}, "np.rot90"),
        ("orient-zero-f64", image.astype(np.float64), {"orient": [0, 0]}, "np.rot90"),
        ("crop", image, {"crop": [100, 50, 900, 800, 0]}, "numpy slice"),
        ("straighten", wide, {"crop": [40, 30, 960, 940, 250]}, "cv2.warpAffine INTER_CUBIC"),
        ("uncut-angle", wide, {"uncut": True, "crop": [80, 70, 900, 860, 180]}, "uncut"),
        ("perspective", image, {"persp": [10, -5, 3, 20, 110, 4, -6]}, "cv2.warpPerspective INTER_CUBIC"),
        (
            "all",
            wide,
            {"orient": [180, 1], "persp": [4, 0, -2, -10, 100, 0, 3], "crop": [60, 40, 940, 900, -80]},
            "cv2.warpPerspective INTER_CUBIC + cv2.warpAffine INTER_CUBIC",
        ),
    ]
    for name, src, spec, op in cases:
        desk, frame = grade._geometry(src, spec)
        text, phone = probe_image(probe, work, f"geometry-{name}", src, ["geometry", spec_token(spec)])
        check_image(diffs, f"geometry {name}", desk, phone, op)
        check_box(diffs, f"geometry {name} frame", frame, parse_box(text))
    values = [8, -12, 5, 0, 120, -4, 6]
    desk = grade._perspective(image, values)
    _text, phone = probe_image(
        probe, work, "perspective", image, ["perspective", *(str(value) for value in values)]
    )
    check_image(diffs, "perspective", desk, phone, "cv2.warpPerspective INTER_CUBIC")


def check_vignette(grade, probe, work: Path, diffs: list[str]) -> None:
    image = f32_image(11, 14)
    frame = (2, 1, 12, 9)
    cases = [
        ("zero", 0.0, 50, 0, 50, 0, None),
        ("dark", -0.35, 50, 0, 50, 0, None),
        ("light", 0.42, 50, 0, 50, 0, None),
        ("shaped", -0.2, 40, -25, 15, 0, None),
        ("highlights", 0.55, 60, 10, 80, 35, None),
        ("frame", -0.5, 30, 0, 40, -10, frame),
    ]
    for name, amount, mid, roundness, feather, highlights, box in cases:
        desk = grade._vignette(image, amount, mid, roundness, feather, highlights, frame=box)
        tail = [str(amount), str(mid), str(roundness), str(feather), str(highlights)]
        tail += ["none"] if box is None else [str(value) for value in box]
        _text, phone = probe_image(probe, work, f"vignette-{name}", image, ["vignette", *tail])
        check_image(diffs, f"vignette {name}", desk, phone, "_vignette")


if __name__ == "__main__":
    sys.exit(main())
