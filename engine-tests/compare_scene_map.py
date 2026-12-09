"""Desktop scene_map.py against the edit-scene-map probe.

The probe binary is not built here. A missing binary prints TOTAL differences: NOT RUN.
"""

from __future__ import annotations

import json
import os
import struct
import tempfile
from pathlib import Path

import cv2
import numpy as np

from edit_compare_common import (
    check_f32,
    check_f64,
    make_parser,
    print_total,
    read_px,
    require_probe,
    run_probe,
    setup_desktop,
    write_px,
)

REGION_NAMES = (
    "person",
    "skin",
    "hair",
    "clothes",
    "sky",
    "foliage",
    "water",
    "built",
    "ground",
    "other",
    "lights",
)
REGION_FLOATS = ("share", "lightness", "spread", "a", "b", "hue", "clippedWhite", "crushedBlack", "confidence")
SWATCH_FLOATS = ("lightness", "a", "b", "share")


def frame() -> np.ndarray:
    rng = np.random.default_rng(1)
    image = np.zeros((256, 256, 3), dtype=np.uint8)
    image[:70] = (70, 120, 210)
    green = np.array([40, 150, 30], dtype=np.int16)
    noise = rng.integers(-18, 19, size=(70, 256, 3))
    image[80:150] = np.clip(green + noise, 0, 255).astype(np.uint8)
    image[150:] = (150, 140, 130)
    image[180:250, 90:150] = (40, 50, 140)
    return image


def probabilities(person: np.ndarray, clothes: float = 0.88, other: float = 0.02) -> np.ndarray:
    out = np.zeros(person.shape + (6,), dtype=np.float32)
    out[..., 0] = 1.0
    body = max(0.0, 1.0 - clothes - other - 0.04)
    out[person, 0] = 0.04
    out[person, 2] = body
    out[person, 4] = clothes
    out[person, 5] = other
    total = out.sum(axis=2, keepdims=True)
    return out / np.maximum(total, 1e-6)


def rejected_probabilities() -> np.ndarray:
    person = np.zeros((256, 256), dtype=bool)
    person[40:180, 20:200] = True
    out = probabilities(person, clothes=0.23, other=0.51)
    out[person, 0] = 0.2
    out[person, 4] = 0.18
    out[person, 5] = 0.4
    out[person, 3] = 0.16
    out[person] /= out[person].sum(axis=1, keepdims=True)
    return out.astype(np.float32)


def close_probabilities() -> np.ndarray:
    out = np.zeros((256, 256, 6), dtype=np.float32)
    out[..., 0] = 1.0
    close = np.zeros((256, 256), dtype=bool)
    close[20:78, 20:78] = True
    speck = np.zeros((256, 256), dtype=bool)
    speck[180:204, 180:205] = True
    for mask in (close, speck):
        out[mask, 0] = 0.04
        out[mask, 1] = 0.40
        out[mask, 2] = 0.02
        out[mask, 3] = 0.50
        out[mask, 5] = 0.04
    return out


def blocks(height: int, width: int, dtype) -> np.ndarray:
    image = np.zeros((height, width, 3), dtype=dtype)
    if dtype == np.float32:
        image[: height // 3] = (0.25, 0.45, 0.85)
        image[height // 3 : 2 * height // 3] = (0.15, 0.55, 0.12)
        image[2 * height // 3 :] = (0.55, 0.50, 0.48)
        return image
    image[: height // 3] = (70, 120, 210)
    image[height // 3 : 2 * height // 3] = (40, 150, 30)
    image[2 * height // 3 :] = (150, 140, 130)
    return image


def parse_values(path: Path) -> dict:
    rows = {"region": {}, "swatch": {}, "ev": None, "main": None}
    for line in path.read_text(encoding="utf-8").splitlines():
        parts = line.split("\t")
        kind = parts[0]
        if kind == "region":
            rows["region"].setdefault(parts[1], {})[parts[2]] = parts[3]
        elif kind == "swatch":
            rows["swatch"].setdefault(int(parts[1]), {})[parts[2]] = parts[3]
        elif kind == "ev":
            rows["ev"] = None if parts[1] == "none" else parts[1]
        elif kind == "main":
            if parts[1] == "none":
                rows["main"] = None
            else:
                if rows["main"] is None:
                    rows["main"] = {}
                rows["main"][parts[1]] = parts[2]
    return rows


def hex_to_f64(text: str) -> float:
    return struct.unpack("<d", bytes.fromhex(text))[0]


def compare_map(diffs: list[str], label: str, found, out: Path, prefix: str, scene_name: str, values_name: str) -> None:
    phone = (out / scene_name).read_text(encoding="utf-8")
    desk = json.dumps(found.as_dict())
    if phone != desk:
        diffs.append(f"{label} json differs")
    values = parse_values(out / values_name)
    for name, region in found.regions.items():
        got = values["region"].get(name)
        if got is None:
            diffs.append(f"{label} region {name} missing")
            continue
        raw = {
            "share": region.share,
            "lightness": region.lightness,
            "spread": region.spread,
            "a": region.a,
            "b": region.b,
            "hue": region.hue,
            "clippedWhite": region.clipped_white,
            "crushedBlack": region.crushed_black,
            "confidence": region.confidence,
        }
        for key in REGION_FLOATS:
            if key not in got:
                diffs.append(f"{label} region {name} {key} missing")
                continue
            check_f64(diffs, f"{label} region {name} {key}", raw[key], hex_to_f64(got[key]))
        if got.get("source") != region.source:
            diffs.append(f"{label} region {name} source {got.get('source')!r} != {region.source!r}")
    if len(values["region"]) != len(found.regions):
        diffs.append(f"{label} region count {len(values['region'])} != {len(found.regions)}")
    if len(found.palette) != len(values["swatch"]):
        diffs.append(f"{label} swatch count {len(values['swatch'])} != {len(found.palette)}")
    for index, swatch in enumerate(found.palette):
        got = values["swatch"].get(index)
        if got is None:
            diffs.append(f"{label} swatch {index} missing")
            continue
        raw = {"lightness": swatch.lightness, "a": swatch.a, "b": swatch.b, "share": swatch.share}
        for key in SWATCH_FLOATS:
            if key not in got:
                diffs.append(f"{label} swatch {index} {key} missing")
                continue
            check_f64(diffs, f"{label} swatch {index} {key}", raw[key], hex_to_f64(got[key]))
        if got.get("region") != swatch.region:
            diffs.append(f"{label} swatch {index} region")
        if got.get("relation") != swatch.relation:
            diffs.append(f"{label} swatch {index} relation")
    if found.ev is None:
        if values["ev"] is not None:
            diffs.append(f"{label} ev present")
    else:
        if values["ev"] is None:
            diffs.append(f"{label} ev missing")
        else:
            check_f64(diffs, f"{label} ev", found.ev, hex_to_f64(values["ev"]))
    if found.main_box is None:
        if values["main"] is not None:
            diffs.append(f"{label} mainBox present")
    else:
        if not values["main"]:
            diffs.append(f"{label} mainBox missing")
        else:
            for key in ("left", "top", "right", "bottom"):
                check_f64(diffs, f"{label} main {key}", found.main_box[key], hex_to_f64(values["main"][key]))
            if int(values["main"]["feather"]) != int(found.main_box["feather"]):
                diffs.append(f"{label} main feather")
    for name in REGION_NAMES:
        phone_mask = read_px(out / f"{prefix}{name}.px")
        check_f32(diffs, f"{label} mask {name}", found.masks[name], phone_mask)


def run_read(diffs, probe, scene_map, label, image, directory: Path, boxes=None, path=None, event=None, twice=False):
    providers = ["CPUExecutionProvider"]
    desk_event = None if event is None else Path(str(event) + "-desk")
    cv2.setRNGSeed(0)
    desk = scene_map.read(image, boxes, path, desk_event, providers)
    desk2 = scene_map.read(image, boxes, path, desk_event, providers) if twice else None
    px = directory / "image.px"
    write_px(px, image)
    args = ["edit-scene-map", "read", str(px), str(directory / "phone"), "--provider", "CPUExecutionProvider"]
    if boxes:
        for box in boxes:
            args.extend(["--box", ",".join(str(int(v)) for v in box)])
    if path is not None:
        args.extend(["--path", str(path)])
    if event is not None:
        args.extend(["--event", str(event)])
    if twice:
        args.append("--twice")
    try:
        run_probe(probe, args)
    except RuntimeError as error:
        diffs.append(f"{label} probe: {error}")
        return
    compare_map(diffs, label, desk, directory / "phone", "mask_", "scene.json", "values.txt")
    if desk2 is not None:
        compare_map(diffs, label + " cached", desk2, directory / "phone", "mask2_", "scene2.json", "values2.txt")


def run_accept(diffs, probe, scene_map, label, probabilities, width, height, faces, directory: Path):
    desk_mask, desk_rows = scene_map._accept(probabilities, faces, width, height)
    px = directory / "prob.px"
    write_px(px, np.ascontiguousarray(probabilities, dtype=np.float32))
    args = ["edit-scene-map", "accept", str(px), str(width), str(height), str(directory / "phone")]
    for box in faces:
        args.extend(["--box", ",".join(str(v) for v in box)])
    try:
        run_probe(probe, args)
    except RuntimeError as error:
        diffs.append(f"{label} probe: {error}")
        return
    phone = read_px(directory / "phone" / "accepted.px")
    desk = desk_mask.astype(np.uint8)
    if phone.shape != desk.shape or phone.dtype != np.uint8 or not np.array_equal(phone, desk):
        diffs.append(f"{label} accept mask differs")
    text = (directory / "phone" / "decisions.json").read_text(encoding="utf-8")
    if text != json.dumps(desk_rows):
        diffs.append(f"{label} decisions json differs")


def clear_recall(scene_map) -> None:
    scene_map._REMEMBERED.clear()
    scene_map._RESIZED.clear()
    scene_map._RESIZED_ORDER.clear()


def main() -> int:
    parser = make_parser("Compare scene_map.py with the edit-scene-map probe.")
    args = parser.parse_args()
    missing = require_probe(args.probe)
    if missing is not None:
        return missing
    setup_desktop(args.desktop)
    os.environ["CULL_ORT_EP"] = "cpu"
    os.environ["FPK_SCENE_MAP_DJANGO_ROOT"] = str(Path(args.desktop))
    if args.models:
        model = Path(args.models)
        if model.is_file():
            os.environ["FPK_PEOPLE_MODEL"] = str(model)
        elif model.is_dir():
            os.environ["FPK_MODELS_DIR"] = str(model)
    from photoCulling.services.cullGrade.editing import scene_map

    diffs: list[str] = []
    with tempfile.TemporaryDirectory(prefix="scene-map-") as tmp:
        root = Path(tmp)
        run_read(diffs, args.probe, scene_map, "frame", frame(), root / "frame")
        teal = np.zeros((128, 128, 3), dtype=np.uint8)
        teal[:] = (20, 150, 160)
        run_read(diffs, args.probe, scene_map, "teal", teal, root / "teal")
        room = np.zeros((160, 160, 3), dtype=np.uint8)
        room[:] = (90, 80, 70)
        room[:24, 100:140] = (230, 230, 228)
        run_read(diffs, args.probe, scene_map, "room", room, root / "room")
        wide = np.zeros((160, 160, 3), dtype=np.uint8)
        wide[:] = (120, 110, 100)
        wide[:50] = (220, 222, 226)
        run_read(diffs, args.probe, scene_map, "wide", wide, root / "wide")
        large = blocks(400, 600, np.uint8)
        run_read(diffs, args.probe, scene_map, "fit", large, root / "fit", boxes=[(200, 80, 40, 40)])
        soft = blocks(48, 48, np.float32)
        run_read(diffs, args.probe, scene_map, "float", soft, root / "float")

        photo = root / "cache-file.bin"
        photo.write_bytes(b"scene-map-cache-bytes")
        run_read(
            diffs,
            args.probe,
            scene_map,
            "cache",
            frame(),
            root / "cache",
            path=photo,
            event=root / "phone-event",
            twice=True,
        )

        figure = np.zeros((256, 256), dtype=bool)
        figure[80:160, 100:140] = True
        run_accept(diffs, args.probe, scene_map, "clothed", probabilities(figure, 0.7, 0.02), 256, 256, [], root / "clothed")
        run_accept(diffs, args.probe, scene_map, "rejected", rejected_probabilities(), 256, 256, [], root / "rejected")
        two = np.zeros((256, 256), dtype=bool)
        two[40:200, 20:120] = True
        two[40:80, 180:220] = True
        run_accept(
            diffs,
            args.probe,
            scene_map,
            "faces",
            probabilities(two, 0.8, 0.02),
            256,
            256,
            [(30, 50, 40, 40), (185, 45, 20, 20)],
            root / "faces",
        )
        beside = np.zeros((256, 256), dtype=bool)
        beside[40:200, 20:90] = True
        beside[40:200, 96:170] = True
        run_accept(
            diffs,
            args.probe,
            scene_map,
            "beside",
            probabilities(beside, 0.8, 0.02),
            256,
            256,
            [(40, 50, 30, 30)],
            root / "beside",
        )
        run_accept(diffs, args.probe, scene_map, "close", close_probabilities(), 256, 256, [], root / "close")

        clear_recall(scene_map)
        rgb = np.zeros((32, 40, 3), dtype=np.uint8)
        rgb[:, :] = (20, 30, 40)
        person = np.zeros((16, 20), dtype=np.float32)
        person[4:12, 4:12] = 1.0
        scene_map.remember(rgb, {"person": person, "skin": np.zeros_like(person)})
        desk = scene_map.recall(rgb, "person")
        write_px(root / "recall-rgb.px", rgb)
        write_px(root / "recall-person.px", person)
        write_px(root / "recall-skin.px", np.zeros_like(person))
        try:
            text = run_probe(
                args.probe,
                [
                    "edit-scene-map",
                    "recall",
                    str(root / "recall-rgb.px"),
                    "person",
                    str(root / "recall-out.px"),
                    "--mask",
                    "person=" + str(root / "recall-person.px"),
                    "--mask",
                    "skin=" + str(root / "recall-skin.px"),
                ],
            )
            if desk is None:
                if text.strip() != "NONE":
                    diffs.append("recall expected NONE")
            else:
                if text.strip() != "OK":
                    diffs.append(f"recall status {text.strip()!r}")
                else:
                    check_f32(diffs, "recall person", desk, read_px(root / "recall-out.px"))
        except RuntimeError as error:
            diffs.append(f"recall probe: {error}")

        clear_recall(scene_map)
        red = np.zeros((32, 32, 3), dtype=np.uint8)
        red[:, :] = (180, 20, 20)
        blue = np.zeros_like(red)
        blue[:, :] = (20, 40, 180)
        mask_a = np.zeros((32, 32), dtype=np.float32)
        mask_a[:8, :] = 1.0
        mask_b = np.zeros_like(mask_a)
        mask_b[24:, :] = 1.0
        scene_map.remember(red, {"person": mask_a})
        scene_map.remember(blue, {"person": mask_b})
        desk_a = scene_map.recall(red, "person")
        desk_b = scene_map.recall(blue, "person")
        write_px(root / "red.px", red)
        write_px(root / "blue.px", blue)
        write_px(root / "mask-a.px", mask_a)
        write_px(root / "mask-b.px", mask_b)
        try:
            text = run_probe(
                args.probe,
                [
                    "edit-scene-map",
                    "recall-two",
                    str(root / "red.px"),
                    str(root / "blue.px"),
                    "person",
                    str(root / "out-a.px"),
                    str(root / "out-b.px"),
                    "--a",
                    "person=" + str(root / "mask-a.px"),
                    "--b",
                    "person=" + str(root / "mask-b.px"),
                ],
            )
            if text.strip() != "OK":
                diffs.append(f"recall-two status {text.strip()!r}")
            else:
                check_f32(diffs, "recall-two first", desk_a, read_px(root / "out-a.px"))
                check_f32(diffs, "recall-two second", desk_b, read_px(root / "out-b.px"))
        except RuntimeError as error:
            diffs.append(f"recall-two probe: {error}")

        person_image = frame()
        write_px(root / "person.px", person_image)
        desk_person = scene_map.person_matte(person_image, [])
        try:
            text = run_probe(args.probe, ["edit-scene-map", "person", str(root / "person.px"), str(root / "person-out.px")])
            status = text.strip()
            if desk_person is None:
                if status != "NONE":
                    diffs.append(f"person status {status!r}, desktop is None")
            elif status != "OK":
                diffs.append(f"person status {status!r}")
            else:
                check_f32(diffs, "person matte", desk_person, read_px(root / "person-out.px"))
        except RuntimeError as error:
            diffs.append(f"person probe: {error}")

        missing_ev = scene_map._exposure_value(root / "no-such-photo.jpg")
        try:
            text = run_probe(args.probe, ["edit-scene-map", "ev", str(root / "no-such-photo.jpg")])
            phone_none = text.strip() == "none"
            if (missing_ev is None) != phone_none:
                diffs.append("ev missing-file disagree")
        except RuntimeError as error:
            diffs.append(f"ev probe: {error}")
        if args.photos:
            from edit_compare_common import iter_photos

            for photo_path in iter_photos(Path(args.photos)):
                desk_ev = scene_map._exposure_value(photo_path)
                try:
                    text = run_probe(args.probe, ["edit-scene-map", "ev", str(photo_path)]).strip()
                except RuntimeError as error:
                    diffs.append(f"ev {photo_path.name}: {error}")
                    continue
                if desk_ev is None:
                    if text != "none":
                        diffs.append(f"ev {photo_path.name} desktop none")
                elif text == "none":
                    diffs.append(f"ev {photo_path.name} probe none")
                else:
                    check_f64(diffs, f"ev {photo_path.name}", desk_ev, hex_to_f64(text))

    return print_total(diffs)


if __name__ == "__main__":
    raise SystemExit(main())
