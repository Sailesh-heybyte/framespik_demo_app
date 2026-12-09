"""Compare auto_settings tone helpers with fpk_probe edit-auto-tone.

Desktop functions, auto_settings.py: _shown 571, _picture_intent 578, _face_target 596,
_measure 543, _preview_work 628, _exposure_step 646, _take_exposure_step 676, _tone 681,
and the contrast / dehaze / PRESENCE block at 1978-1986.

Float32 images are bit-exact. Slider numbers and Python floats are bit-exact, except
_exposure_step, which is float64 (math.log2 and **), compared at 1e-12 relative.
Mask bits are decisions: any difference counts. The thumbnail uses the uint8 pixel rule
(op: Image.thumbnail). Tone renders go through apply_grade (op: apply_grade).
"""

from __future__ import annotations

import struct
import tempfile
from pathlib import Path

import numpy as np
from PIL import Image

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


def hex64(value) -> str:
    return struct.pack("<d", float(value)).hex()


def unhex(text: str) -> float:
    return struct.unpack("<d", bytes.fromhex(text))[0]


def parse_probe(text: str) -> dict:
    out: dict = {"sliders": {}}
    for line in text.splitlines():
        parts = line.split()
        if not parts:
            continue
        if parts[0] == "slider" and len(parts) == 3:
            out["sliders"][parts[1]] = unhex(parts[2])
        elif parts[0] == "intent":
            out["intent"] = parts[1]
        elif len(parts) == 2 and len(parts[1]) == 16 and all(c in "0123456789abcdef" for c in parts[1]):
            out[parts[0]] = unhex(parts[1])
        else:
            out[parts[0]] = " ".join(parts[1:])
    return out


def check_bits(diffs: list[str], name: str, desk, phone, op: str) -> None:
    if hex64(desk) != hex64(phone):
        diffs.append(f"{name}: {hex64(desk)} != {hex64(phone)} ({desk!r} vs {phone!r}), op: {op}")


def check_exact_mask(diffs: list[str], name: str, desk: np.ndarray, phone: np.ndarray) -> None:
    left = np.ascontiguousarray(desk.astype(np.uint8))
    right = np.ascontiguousarray(phone)
    if left.shape != right.shape or left.dtype != right.dtype or not np.array_equal(left, right):
        diffs.append(f"{name}: mask bits differ {left.shape} vs {getattr(right, 'shape', None)}, op: cv2.resize")


def ramp_u8(height: int, width: int) -> np.ndarray:
    yy, xx = np.mgrid[0:height, 0:width]
    red = (xx * 255 // max(width - 1, 1)).astype(np.uint8)
    green = (yy * 255 // max(height - 1, 1)).astype(np.uint8)
    blue = ((xx + yy) * 255 // max(width + height - 2, 1)).astype(np.uint8)
    return np.stack([red, green, blue], axis=-1)


def face_mask(shape, box) -> np.ndarray:
    mask = np.zeros(shape, dtype=np.uint8)
    y, x, h, w = box
    mask[y : y + h, x : x + w] = 1
    return mask


def write_mask(path: Path, mask: np.ndarray | None) -> str:
    if mask is None:
        return "-"
    write_px(path, np.ascontiguousarray(mask.astype(np.uint8)))
    return str(path)


def desktop_work(auto, image, skin=None, face=None, grey=None, clipped=0.0, develop="", bias=None):
    return auto.WorkCopy(
        image=Image.fromarray(np.ascontiguousarray(image), "RGB"),
        face_mask=None if face is None else face.astype(bool),
        bias={} if bias is None else dict(bias),
        develop=develop,
        skin_mask=None if skin is None else skin.astype(bool),
        grey_mask=None if grey is None else grey.astype(bool),
        clipped=float(clipped),
    )


def run_shown(diffs, probe, auto, tmp: Path, name: str, image, stops: float) -> None:
    src = tmp / f"{name}-u8.px"
    rgb_path = tmp / f"{name}-rgb.px"
    light_path = tmp / f"{name}-light.px"
    write_px(src, image)
    try:
        run_probe(probe, ["edit-auto-tone", "shown", str(src), repr(stops), str(rgb_path), str(light_path)])
    except RuntimeError as error:
        diffs.append(f"{name}: probe {error}, op: powf")
        return
    desk_rgb, desk_light = auto._shown(desktop_work(auto, image), stops)
    check_f32(diffs, f"{name} rgb", desk_rgb, read_px(rgb_path))
    check_f32(diffs, f"{name} light", desk_light, read_px(light_path))


def run_intent(diffs, probe, auto, tmp: Path, name: str, image, skin, face, scene, light, faces, stops) -> None:
    src = tmp / f"{name}-u8.px"
    grey_path = tmp / f"{name}-grey.px"
    write_px(src, image)
    skin_arg = write_mask(tmp / f"{name}-skin.px", skin)
    face_arg = write_mask(tmp / f"{name}-face.px", face)
    try:
        text = run_probe(
            probe,
            ["edit-auto-tone", "intent", str(src), skin_arg, face_arg, scene, light, str(faces), repr(stops), str(grey_path)],
        )
    except RuntimeError as error:
        diffs.append(f"{name}: probe {error}, op: np.log")
        return
    phone = parse_probe(text)
    work = desktop_work(auto, image, skin, face)
    intent, stats = auto._picture_intent(work, auto.SceneReading(scene=scene, light=light, faces=faces), stops)
    if phone.get("intent") != intent:
        diffs.append(f"{name}: intent {phone.get('intent')!r} != {intent!r}, op: np.log")
    for key in ("key", "face", "clip", "mean"):
        check_bits(diffs, f"{name} {key}", stats[key], phone[key], "np.log" if key == "key" else "np.mean")
    check_f32(diffs, f"{name} grey", stats["grey"], read_px(grey_path))


def run_face(diffs, probe, auto, tmp: Path, name: str, image, skin, face) -> None:
    src = tmp / f"{name}-u8.px"
    write_px(src, image)
    skin_arg = write_mask(tmp / f"{name}-skin.px", skin)
    face_arg = write_mask(tmp / f"{name}-face.px", face)
    try:
        text = run_probe(probe, ["edit-auto-tone", "face", str(src), skin_arg, face_arg])
    except RuntimeError as error:
        diffs.append(f"{name}: probe {error}, op: np.percentile")
        return
    phone = parse_probe(text)
    desk = auto._face_target(desktop_work(auto, image, skin, face), auto.SceneReading(scene="portrait"))
    check_bits(diffs, name, desk, phone["value"], "np.percentile")


def run_measure(diffs, probe, auto, tmp: Path, name: str, rgb, skin, face) -> None:
    src = tmp / f"{name}-f32.px"
    write_px(src, np.ascontiguousarray(rgb.astype(np.float32)))
    skin_arg = write_mask(tmp / f"{name}-skin.px", skin)
    face_arg = write_mask(tmp / f"{name}-face.px", face)
    try:
        text = run_probe(probe, ["edit-auto-tone", "measure", str(src), skin_arg, face_arg])
    except RuntimeError as error:
        diffs.append(f"{name}: probe {error}, op: cv2.blur")
        return
    phone = parse_probe(text)
    desk = auto._measure(np.ascontiguousarray(rgb.astype(np.float32)), desktop_work(auto, np.zeros(rgb.shape, np.uint8), skin, face))
    for key, op in (
        ("key", "np.log"),
        ("face", "np.mean"),
        ("top", "np.percentile"),
        ("bright", "cv2.blur"),
        ("clip", "np.mean"),
        ("floor", "np.percentile"),
        ("low", "np.percentile"),
    ):
        check_bits(diffs, f"{name} {key}", desk[key], phone[key], op)


def run_step(diffs, probe, name: str, measured: dict, scene: str, light: str, faces: int, face_target: float, allowed: float, target: float, auto) -> None:
    reading = auto.SceneReading(scene=scene, light=light, faces=faces)
    desk = auto._exposure_step(measured, reading, face_target, allowed, target)
    args = [
        "edit-auto-tone",
        "step",
        repr(measured["key"]),
        repr(measured["face"]),
        repr(measured["top"]),
        repr(measured["bright"]),
        repr(measured["clip"]),
        repr(measured["floor"]),
        repr(measured["low"]),
        scene,
        light,
        str(faces),
        repr(face_target),
        repr(allowed),
        repr(target),
    ]
    try:
        text = run_probe(probe, args)
    except RuntimeError as error:
        diffs.append(f"{name}: probe {error}, op: math.log2")
        return
    phone = parse_probe(text)
    check_f64(diffs, name, desk, phone["step"])


def run_take(diffs, probe, auto, name: str, exposure, step: float) -> None:
    values = {} if exposure is None else {"exposure": exposure}
    auto._take_exposure_step(values, step)
    try:
        text = run_probe(probe, ["edit-auto-tone", "take", "none" if exposure is None else repr(exposure), repr(step)])
    except RuntimeError as error:
        diffs.append(f"{name}: probe {error}, op: round")
        return
    phone = parse_probe(text)
    check_bits(diffs, name, values["exposure"], phone["exposure"], "round")


def run_preview(diffs, probe, auto, tmp: Path, name: str, image, skin, face, grey) -> None:
    src = tmp / f"{name}-u8.px"
    write_px(src, image)
    skin_arg = write_mask(tmp / f"{name}-skin.px", skin)
    face_arg = write_mask(tmp / f"{name}-face.px", face)
    grey_arg = write_mask(tmp / f"{name}-grey.px", grey)
    out_u8 = tmp / f"{name}-out.px"
    out_skin = tmp / f"{name}-out-skin.px"
    out_face = tmp / f"{name}-out-face.px"
    out_grey = tmp / f"{name}-out-grey.px"
    try:
        text = run_probe(
            probe,
            ["edit-auto-tone", "preview", str(src), skin_arg, face_arg, grey_arg, str(out_u8), str(out_skin), str(out_face), str(out_grey)],
        )
    except RuntimeError as error:
        diffs.append(f"{name}: probe {error}, op: Image.thumbnail")
        return
    phone = parse_probe(text)
    built = desktop_work(auto, image, skin, face, grey, clipped=0.25, develop="look=color")
    built.white_neutral = True
    desk = auto._preview_work(built)
    check_pixels(diffs, f"{name} image", np.asarray(desk.image), read_px(out_u8), "Image.thumbnail")
    for label, desk_mask, flag, path in (
        ("skin", desk.skin_mask, phone.get("skin"), out_skin),
        ("face", desk.face_mask, phone.get("face"), out_face),
        ("grey", desk.grey_mask, phone.get("grey"), out_grey),
    ):
        if desk_mask is None:
            if flag != "none":
                diffs.append(f"{name} {label}: expected none, op: cv2.resize")
        else:
            if flag != "px":
                diffs.append(f"{name} {label}: probe said {flag}, op: cv2.resize")
            else:
                check_exact_mask(diffs, f"{name} {label}", desk_mask.astype(np.uint8), read_px(path))
    if phone.get("develop") != "look=color":
        diffs.append(f"{name}: develop {phone.get('develop')!r}, op: Image.thumbnail")
    check_bits(diffs, f"{name} clipped", 0.25, phone["clipped"], "Image.thumbnail")
    if phone.get("whiteNeutral") != "1":
        diffs.append(f"{name}: whiteNeutral {phone.get('whiteNeutral')!r}, op: Image.thumbnail")


# auto_settings.py:1978-1986. Checked against the file before the numbers are trusted.
AFTER_LINES = {
    1978: "grey = rgb.mean(axis=2)",
    1979: "spread = float(np.percentile(grey, 95) - np.percentile(grey, 5))",
    1980: "contrast = (0.62 - spread) * 60.0",
    1981: "if reading.light == 'stage':",
    1982: "contrast = min(contrast, 5.0)",
    1983: "values['contrast'] = int(round(max(-4.0, min(18.0, contrast))))",
    1984: "if reading.scene == 'hazy' and intent != 'low':",
    1985: "values['dehaze'] = 18",
    1986: "values.update(PRESENCE.get(reading.scene, PRESENCE['general']))",
}


def check_after_source(diffs: list[str], desktop: Path) -> None:
    path = desktop / "photoCulling" / "services" / "cullGrade" / "editing" / "auto_settings.py"
    if not path.is_file():
        diffs.append(f"auto_settings.py missing at {path}")
        return
    lines = path.read_text(encoding="utf-8").splitlines()
    for number, text in AFTER_LINES.items():
        got = lines[number - 1].strip() if 1 <= number <= len(lines) else ""
        if got != text:
            diffs.append(f"auto_settings.py:{number} is {got!r}, the port transcribed {text!r}")


def desktop_after(auto, values: dict, scene: str, light: str, intent: str, rgb: np.ndarray) -> None:
    """auto_settings.py:1978-1986, same names as the desktop block."""
    reading = auto.SceneReading(scene=scene, light=light)
    grey = np.ascontiguousarray(rgb.astype(np.float32)).mean(axis=2)
    spread = float(np.percentile(grey, 95) - np.percentile(grey, 5))
    contrast = (0.62 - spread) * 60.0
    if reading.light == "stage":
        contrast = min(contrast, 5.0)
    values["contrast"] = int(round(max(-4.0, min(18.0, contrast))))
    if reading.scene == "hazy" and intent != "low":
        values["dehaze"] = 18
    values.update(auto.PRESENCE.get(reading.scene, auto.PRESENCE["general"]))


def run_after(diffs, probe, auto, tmp: Path, name: str, rgb, scene: str, light: str, intent: str, start: dict) -> None:
    src = tmp / f"{name}-f32.px"
    write_px(src, np.ascontiguousarray(rgb.astype(np.float32)))
    args = ["edit-auto-tone", "after", str(src), scene, light, intent]
    for key, value in start.items():
        args.append(f"{key}={repr(value)}")
    try:
        text = run_probe(probe, args)
    except RuntimeError as error:
        diffs.append(f"{name}: probe {error}, op: np.percentile")
        return
    phone = parse_probe(text)
    values = dict(start)
    desktop_after(auto, values, scene, light, intent, rgb)
    if set(phone["sliders"]) != set(values):
        diffs.append(f"{name}: keys {sorted(phone['sliders'])} != {sorted(values)}, op: np.percentile")
    for key, value in values.items():
        if key not in phone["sliders"]:
            continue
        check_bits(diffs, f"{name} {key}", value, phone["sliders"][key], "round" if key == "contrast" else "PRESENCE")


def slider_args(values: dict, bias: dict | None = None) -> list[str]:
    args = []
    for key, value in values.items():
        args.append(f"{key}={repr(value)}")
    for key, value in (bias or {}).items():
        args.append(f"bias:{key}={repr(value)}")
    return args


def run_tone(diffs, probe, auto, tmp: Path, name: str, image, skin, face, scene, light, faces, clipped, develop, values, bias=None, prior=None) -> None:
    src = tmp / f"{name}-u8.px"
    write_px(src, image)
    skin_arg = write_mask(tmp / f"{name}-skin.px", skin)
    face_arg = write_mask(tmp / f"{name}-face.px", face)
    mode = "tone"
    paths = [str(src)]
    if prior is not None:
        mode = "section"
        prior_path = tmp / f"{name}-prior.px"
        write_px(prior_path, np.ascontiguousarray(prior.astype(np.float32)))
        paths.append(str(prior_path))
    paths.extend([skin_arg, face_arg, scene, light, str(faces), repr(clipped), "-" if not develop else develop])
    try:
        text = run_probe(probe, ["edit-auto-tone", mode, *paths, *slider_args(values, bias)])
    except RuntimeError as error:
        diffs.append(f"{name}: probe {error}, op: apply_grade")
        return
    phone = parse_probe(text)
    work = desktop_work(auto, image, skin, face, clipped=clipped, develop=develop, bias=bias)
    reading = auto.SceneReading(scene=scene, light=light, faces=faces)
    desk_values = dict(values)
    if prior is None:
        desk_values, intent, parametric = auto._tone(work, desk_values, reading)
    else:
        desk_values, intent, parametric = auto._tone(work, desk_values, reading)
        desktop_after(auto, desk_values, scene, light, intent, prior)
    if parametric is not None:
        diffs.append(f"{name}: desktop parametric was not None, op: apply_grade")
    if phone.get("intent") != intent:
        diffs.append(f"{name}: intent {phone.get('intent')!r} != {intent!r}, op: apply_grade")
    if set(phone["sliders"]) != set(desk_values):
        diffs.append(f"{name}: keys {sorted(phone['sliders'])} != {sorted(desk_values)}, op: apply_grade")
    for key, value in desk_values.items():
        if key not in phone["sliders"]:
            continue
        check_bits(diffs, f"{name} {key}", value, phone["sliders"][key], "apply_grade")


def synthetic(diffs, probe, auto, tmp: Path) -> None:
    small = ramp_u8(12, 16)
    for stops in (0.0, 0.35, -0.5, 1.0):
        run_shown(diffs, probe, auto, tmp, f"shown-{stops}", small, stops)
    dark = np.zeros((24, 32, 3), np.uint8)
    dark[4:16, 8:22] = (40, 28, 22)
    skin = face_mask(dark.shape[:2], (6, 10, 8, 8))
    run_intent(diffs, probe, auto, tmp, "intent-portrait", small, None, None, "portrait", "daylight", 1, 0.0)
    run_intent(diffs, probe, auto, tmp, "intent-night", dark, skin, None, "night", "night", 1, 0.0)
    run_intent(diffs, probe, auto, tmp, "intent-hazy", small, None, face_mask(small.shape[:2], (2, 3, 6, 8)), "hazy", "daylight", 0, 0.2)
    run_face(diffs, probe, auto, tmp, "face-none", small, None, None)
    run_face(diffs, probe, auto, tmp, "face-skin", dark, skin, None)
    tiny = ramp_u8(8, 8)
    run_face(diffs, probe, auto, tmp, "face-few-whites", tiny, face_mask(tiny.shape[:2], (1, 1, 4, 4)), None)

    rgb = small.astype(np.float32) / 255.0
    run_measure(diffs, probe, auto, tmp, "measure-plain", rgb, None, None)
    run_measure(diffs, probe, auto, tmp, "measure-skin", dark.astype(np.float32) / 255.0, skin, None)

    measured = {
        "key": 0.08,
        "face": 0.12,
        "top": 0.96,
        "bright": 0.01,
        "clip": 0.002,
        "floor": 0.02,
        "low": 0.05,
    }
    run_step(diffs, probe, "step-face-dark", measured, "portrait", "daylight", 1, 0.30, 0.012, 0.17, auto)
    bright = dict(measured, face=0.70, key=0.20)
    run_step(diffs, probe, "step-face-bright", bright, "portrait", "daylight", 2, 0.30, 0.012, 0.17, auto)
    held = dict(measured, face=0.40, key=0.16)
    run_step(diffs, probe, "step-face-held", held, "group", "daylight", 1, 0.30, 0.012, 0.17, auto)
    no_face = dict(measured, face=-1.0, key=0.09)
    run_step(diffs, probe, "step-noface", no_face, "landscape", "daylight", 0, 0.30, 0.012, 0.15, auto)
    run_step(diffs, probe, "step-night", measured, "night", "night", 0, 0.30, 0.012, 0.05, auto)
    clipped = dict(measured, face=0.10, clip=0.05, key=0.06)
    run_step(diffs, probe, "step-clip", clipped, "portrait", "daylight", 1, 0.30, 0.012, 0.17, auto)

    for name, exposure, step in (
        ("take-missing", None, 0.15),
        ("take-zero", 0.0, -0.176),
        ("take-tenth", 10.0, 0.026),
        ("take-hi", 40.0, 2.0),
        ("take-lo", -40.0, -2.0),
        ("take-tie", 7.25, 0.0),
    ):
        run_take(diffs, probe, auto, name, exposure, step)

    wide = ramp_u8(180, 300)
    wide_skin = face_mask(wide.shape[:2], (40, 80, 50, 40))
    wide_face = face_mask(wide.shape[:2], (30, 70, 80, 70))
    wide_grey = face_mask(wide.shape[:2], (0, 0, 20, 300))
    run_preview(diffs, probe, auto, tmp, "preview-wide", wide, wide_skin, wide_face, wide_grey)
    run_preview(diffs, probe, auto, tmp, "preview-small", small, None, None, None)
    run_preview(diffs, probe, auto, tmp, "preview-dark", dark, skin, None, skin)

    prior = (small.astype(np.float32) / 255.0)
    run_after(diffs, probe, auto, tmp, "after-general", prior, "general", "daylight", "normal", {"warmth": 3})
    run_after(diffs, probe, auto, tmp, "after-stage", prior, "landscape", "stage", "normal", {})
    run_after(diffs, probe, auto, tmp, "after-hazy", prior, "hazy", "daylight", "high", {})
    run_after(diffs, probe, auto, tmp, "after-hazy-low", prior, "hazy", "daylight", "low", {"clarity": 1})
    run_after(diffs, probe, auto, tmp, "after-portrait", prior, "portrait", "warm", "normal", {})
    run_after(diffs, probe, auto, tmp, "after-night", prior, "night", "night", "low", {})
    run_after(diffs, probe, auto, tmp, "after-unknown", prior, "studio", "daylight", "normal", {})

    run_tone(diffs, probe, auto, tmp, "tone-dark", dark, skin, None, "night", "night", 1, 0.0, "", {})
    run_tone(diffs, probe, auto, tmp, "tone-ramp", small, None, None, "landscape", "daylight", 0, 0.0, "", {"exposure": 0.0})
    run_tone(
        diffs, probe, auto, tmp, "tone-bias", small, None, None, "general", "daylight", 0, 0.0, "", {"exposure": 0.0}, {"warmth": 5.0}
    )
    run_tone(
        diffs,
        probe,
        auto,
        tmp,
        "section-ramp",
        small,
        None,
        None,
        "hazy",
        "daylight",
        0,
        0.01,
        "",
        {"warmth": 2},
        None,
        prior,
    )


def photo_cases(diffs, probe, auto, tmp: Path, photos: Path) -> None:
    for path in iter_photos(photos):
        try:
            image = Image.open(path).convert("RGB")
        except Exception as error:
            diffs.append(f"{path.name}: {error}, op: Image.open")
            continue
        image.thumbnail((96, 96), Image.Resampling.BILINEAR)
        arr = np.asarray(image)
        if arr.ndim != 3 or arr.shape[2] != 3:
            diffs.append(f"{path.name}: not RGB, op: Image.thumbnail")
            continue
        safe = path.stem.replace(" ", "_")
        run_shown(diffs, probe, auto, tmp, f"photo-shown-{safe}", arr, 0.0)
        rgb = arr.astype(np.float32) / 255.0
        run_measure(diffs, probe, auto, tmp, f"photo-measure-{safe}", rgb, None, None)
        run_face(diffs, probe, auto, tmp, f"photo-face-{safe}", arr, None, None)
        run_after(diffs, probe, auto, tmp, f"photo-after-{safe}", rgb, "general", "daylight", "normal", {})


def main() -> int:
    parser = make_parser("Compare auto_settings tone (_tone and the contrast block) with edit-auto-tone.")
    args = parser.parse_args()
    missing = require_probe(args.probe)
    if missing is not None:
        return missing
    setup_desktop(args.desktop)
    from photoCulling.services.cullGrade.editing import auto_settings as auto

    diffs: list[str] = []
    check_after_source(diffs, args.desktop)
    with tempfile.TemporaryDirectory(prefix="fpk-auto-tone-") as folder:
        tmp = Path(folder)
        synthetic(diffs, probe=args.probe, auto=auto, tmp=tmp)
        if args.photos:
            photo_cases(diffs, args.probe, auto, tmp, args.photos)
    return print_total(diffs)


if __name__ == "__main__":
    raise SystemExit(main())
