"""Desktop read_scene / read_light / camera_exposure against the C++ probe.

The probe command is ``edit-auto_exposure_scene``. Scene and light cases are
synthetic float32 frames written as ``.px``. Exposure cases are a JPEG, a
missing raw, an empty raw, and any photos passed with ``--photos``.
"""

from __future__ import annotations

import json
import struct
import tempfile
from pathlib import Path

import numpy as np
from PIL import Image

from edit_compare_common import (
    check_f64,
    iter_photos,
    make_parser,
    print_total,
    require_probe,
    run_probe,
    setup_desktop,
    write_px,
)


def _f64(hex_text: str) -> float:
    return struct.unpack("<d", bytes.fromhex(hex_text))[0]


def _fields(text: str) -> dict[str, str]:
    out = {}
    for line in text.splitlines():
        if not line.strip():
            continue
        key, value = line.split("=", 1)
        out[key] = value
    return out


def _scene_cases():
    """Frames chosen so the desktop branches in read_scene and read_light all run."""
    height, width = 90, 120
    dark_count = int(0.04 * height * width)

    grey = np.full((height, width, 3), 0.4, np.float32)
    yield "grey", grey, [], None

    # 6x6 bright pixels is more than 0.2% of the frame, so the night branch's light count trips.
    night = np.full((height, width, 3), 0.01, np.float32)
    night[10:16, 10:16] = 0.95
    yield "night", night, [], None

    high = np.full((height, width, 3), 0.92, np.float32)
    high.reshape(-1, 3)[:dark_count] = 0.02
    yield "high", high, [], None

    low = np.full((height, width, 3), 0.12, np.float32)
    low.reshape(-1, 3)[: dark_count * 3] = 0.01
    yield "low", low, [], None

    indoor = np.full((height, width, 3), (0.30, 0.24, 0.16), np.float32)
    indoor.reshape(-1, 3)[:dark_count] = (0.05, 0.04, 0.03)
    yield "indoor", indoor, [], None

    general = np.full((height, width, 3), 0.35, np.float32)
    general[:, :40] = 0.08
    general[:, 80:] = 0.7
    yield "general", general, [], None

    sunset = np.full((height, width, 3), 0.18, np.float32)
    sunset[: height // 3] = (0.55, 0.32, 0.22)
    yield "sunset", sunset, [], None

    sky = np.full((height, width, 3), 0.4, np.float32)
    sky[: height // 3] = (0.45, 0.55, 0.75)
    yield "sky", sky, [], None

    stage = np.full((height, width, 3), (0.05, 0.15, 0.85), np.float32)
    yield "stage", stage, [], None

    foliage = np.full((height, width, 3), 0.4, np.float32)
    foliage[20:, 10:] = (0.25, 0.45, 0.2)
    yield "foliage", foliage, [], None

    mixed = np.full((height, width, 3), (0.45, 0.28, 0.22), np.float32)
    mixed[:, 2:40] = (0.72, 0.66, 0.55)
    mixed[:, 80:118] = (0.55, 0.66, 0.72)
    yield "mixed", mixed, [], None

    portrait = np.full((height, width, 3), 0.4, np.float32)
    portrait[16:40, 24:44] = (0.55, 0.40, 0.32)
    yield "portrait", portrait, [(24, 16, 20, 24)], None

    group = np.full((height, width, 3), 0.4, np.float32)
    yield "group", group, [(2, 2, 6, 6), (20, 2, 6, 6), (40, 2, 6, 6)], None

    back = np.full((height, width, 3), 0.7, np.float32)
    back[20:36, 28:44] = (0.08, 0.06, 0.05)
    yield "backlit", back, [(28, 20, 16, 16)], None

    warm_face = np.full((height, width, 3), (0.32, 0.22, 0.16), np.float32)
    warm_face[30:60, 50:80] = (0.45, 0.32, 0.25)
    yield "warm-face", warm_face, [(50, 30, 30, 30)], None

    yield "high-iso", grey, [], 6400.0
    yield "iso-zero", grey, [], 0.0
    # Brightness changes across the frame, so a wrong face rectangle changes face_light.
    varied = np.full((height, width, 3), 0.2, np.float32)
    varied[:, 40:] = 0.8
    # A box that starts off the left edge: the slice stop is still positive.
    yield "clipped-box", varied, [(-4, 2, 10, 8)], None
    # Negative stop (y + h < 0) counts from the bottom, the way a numpy slice does.
    yield "negative-stop", varied, [(-80, -70, 4, 3)], None


def _check_reading(diffs: list[str], name: str, desk, phone: dict[str, str]) -> None:
    for field in ("scene", "light", "dominant"):
        if str(getattr(desk, field)) != phone.get(field, ""):
            diffs.append(f"{name} {field}: {getattr(desk, field)!r} != {phone.get(field, '')!r}")
    tags = ",".join(desk.tags)
    if tags != phone.get("tags", ""):
        diffs.append(f"{name} tags: {tags!r} != {phone.get('tags', '')!r}")
    if str(desk.faces) != phone.get("faces", ""):
        diffs.append(f"{name} faces: {desk.faces} != {phone.get('faces', '')}")
    if desk.face_light is None:
        if phone.get("face_light") != "none":
            diffs.append(f"{name} face_light: None != {phone.get('face_light')}")
    else:
        if phone.get("face_light") in (None, "none"):
            diffs.append(f"{name} face_light: {desk.face_light} != none")
        else:
            check_f64(diffs, f"{name} face_light", desk.face_light, _f64(phone["face_light"]))
    check_f64(diffs, f"{name} key", desk.key, _f64(phone["key"]))
    if desk.iso is None:
        if phone.get("iso") != "none":
            diffs.append(f"{name} iso: None != {phone.get('iso')}")
    else:
        if phone.get("iso") in (None, "none"):
            diffs.append(f"{name} iso: {desk.iso} != none")
        else:
            check_f64(diffs, f"{name} iso", float(desk.iso), _f64(phone["iso"]))


def _exposure(diffs, name, desk, phone_text: str) -> None:
    phone = _fields(phone_text)
    if "exposure" not in phone:
        diffs.append(f"{name}: probe did not print exposure")
        return
    check_f64(diffs, name, float(desk), _f64(phone["exposure"]))


def main() -> int:
    parser = make_parser("read_scene, read_light, and camera_exposure")
    parser.add_argument("--edit-data", type=Path)
    args = parser.parse_args()
    missing = require_probe(args.probe)
    if missing is not None:
        return missing
    setup_desktop(args.desktop)
    from photoCulling.services.cullGrade.editing.auto_settings import camera_exposure, read_light, read_scene

    diffs: list[str] = []
    edit_data = [str(args.edit_data)] if args.edit_data else []
    with tempfile.TemporaryDirectory(prefix="fpk-auto-exposure-") as tmp:
        root = Path(tmp)
        for name, rgb, faces, iso in _scene_cases():
            px = root / f"{name}.px"
            write_px(px, np.ascontiguousarray(rgb, dtype=np.float32))
            iso_text = "none" if iso is None else repr(float(iso))
            box_args = [str(part) for box in faces for part in box]
            try:
                phone = _fields(run_probe(args.probe, ["edit-auto_exposure_scene", "scene", str(px), iso_text, *box_args]))
            except RuntimeError as err:
                diffs.append(f"{name}: probe {err}")
                continue
            desk = read_scene(np.ascontiguousarray(rgb, dtype=np.float32), list(faces), iso)
            _check_reading(diffs, name, desk, phone)
            try:
                light_text = run_probe(args.probe, ["edit-auto_exposure_scene", "light", str(px)])
            except RuntimeError as err:
                diffs.append(f"{name} light: probe {err}")
                continue
            kind, dominant = read_light(np.ascontiguousarray(rgb, dtype=np.float32))
            light = _fields(light_text)
            if light.get("light") != kind or light.get("dominant") != dominant:
                diffs.append(f"{name} light: {(kind, dominant)!r} != {(light.get('light'), light.get('dominant'))!r}")

        mixed = np.full((90, 120, 3), (0.45, 0.28, 0.22), np.float32)
        mixed[:, 2:40] = (0.72, 0.66, 0.55)
        mixed[:, 80:118] = (0.55, 0.66, 0.72)
        mask = np.zeros(mixed.shape[:2], np.uint8)
        mask[:, 2:40] = 1
        mask[:, 80:118] = 1
        rgb_px = root / "masked.px"
        mask_px = root / "masked-grey.px"
        write_px(rgb_px, mixed)
        write_px(mask_px, mask)
        try:
            phone = _fields(run_probe(args.probe, ["edit-auto_exposure_scene", "light", str(rgb_px), str(mask_px)]))
            kind, dominant = read_light(mixed, mask.astype(bool))
            if phone.get("light") != kind or phone.get("dominant") != dominant:
                diffs.append(f"masked light: {(kind, dominant)!r} != {(phone.get('light'), phone.get('dominant'))!r}")
        except RuntimeError as err:
            diffs.append(f"masked light: probe {err}")

        jpeg = root / "plain.jpg"
        Image.fromarray(np.full((8, 8, 3), 128, np.uint8), "RGB").save(jpeg, quality=95)
        empty_raw = root / "empty.dng"
        empty_raw.write_bytes(b"")
        missing_raw = root / "missing.CR3"
        profile = root / "standard.json"
        profile.write_text(json.dumps({"profile": "standard"}), encoding="utf-8")
        exposures = [
            ("jpeg", jpeg, None),
            ("jpeg-standard", jpeg, {"profile": "standard"}),
            ("missing-raw", missing_raw, None),
            ("empty-raw", empty_raw, None),
            ("empty-raw-standard", empty_raw, {"profile": "standard"}),
            ("empty-raw-again", empty_raw, None),
        ]
        if args.photos:
            for photo in iter_photos(args.photos):
                exposures.append((photo.name, photo, None))
                exposures.append((photo.name + "-standard", photo, {"profile": "standard"}))
        for name, photo, edit in exposures:
            profile_arg = "none"
            if edit is not None:
                profile_path = root / f"{name}.json"
                profile_path.write_text(json.dumps(edit), encoding="utf-8")
                profile_arg = str(profile_path)
            try:
                phone = run_probe(
                    args.probe,
                    ["edit-auto_exposure_scene", "exposure", str(photo), profile_arg, *edit_data],
                )
            except RuntimeError as err:
                diffs.append(f"{name}: probe {err}")
                continue
            desk = camera_exposure(Path(photo), edit)
            _exposure(diffs, name, desk, phone)
    return print_total(diffs)


if __name__ == "__main__":
    raise SystemExit(main())
