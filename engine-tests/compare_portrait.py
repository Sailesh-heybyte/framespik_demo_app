"""Desktop portrait.py against the edit-portrait probe.

Retouch cases pass the same face the desktop built, so this compare does not
depend on face detection. apply_portrait on a photo does: that calls
detect_faces (portrait_faces).
"""

from __future__ import annotations

import json
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

import numpy as np
from PIL import Image

from edit_compare_common import (
    check_f32,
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


def parse_norm(text: str) -> tuple[dict[str, int], int]:
    values: dict[str, int] = {}
    off = None
    for line in text.splitlines():
        if not line.strip():
            continue
        key, raw = line.split()
        if key == "off":
            off = int(raw)
        else:
            values[key] = int(raw)
    if off is None:
        raise RuntimeError(f"probe normalize missing off line: {text!r}")
    return values, off


def check_norm(diffs: list[str], name: str, raw, probe, desktop_norm, desktop_off, tmp: Path) -> None:
    path = tmp / f"{name}.json"
    path.write_text(json.dumps(raw), encoding="utf-8")
    try:
        desk = desktop_norm(raw)
        desk_off = desktop_off(desk)
        desk_err = None
    except OverflowError:
        desk = None
        desk_off = None
        desk_err = "OverflowError"
    except Exception as exc:  # noqa: BLE001 - the desktop's own exception is the result
        diffs.append(f"{name}: desktop {type(exc).__name__}: {exc}")
        return
    try:
        text = run_probe(probe, ["edit-portrait", "normalize", str(path)])
    except RuntimeError as exc:
        if desk_err == "OverflowError":
            return
        diffs.append(f"{name}: probe {exc}")
        return
    if desk_err == "OverflowError":
        diffs.append(f"{name}: desktop OverflowError, probe returned a dict")
        return
    phone, off = parse_norm(text)
    if phone != desk:
        diffs.append(f"{name}: normalize {phone} != {desk}")
    if off != int(bool(desk_off)):
        diffs.append(f"{name}: portrait_is_off {off} != {int(bool(desk_off))}")


def face_args(face, scale: float) -> list[str]:
    box = face.box
    points = (face.eye_a, face.eye_b, face.nose, face.mouth_a, face.mouth_b)
    args = [float64_bits(scale), str(box[0]), str(box[1]), str(box[2]), str(box[3])]
    for point in points:
        args.append(float64_bits(point[0]))
        args.append(float64_bits(point[1]))
    return args


def skin(height: int, width: int, color=(168, 126, 104)) -> np.ndarray:
    frame = np.zeros((height, width, 3), dtype=np.uint8)
    frame[:, :] = color
    return frame


def run_retouch(diffs, name, frame, values, face, scale, op, probe, retouch, normalize, tmp: Path) -> np.ndarray:
    src = np.ascontiguousarray(frame)
    desk = src.copy()
    retouch(desk, face, normalize(values), scale)
    in_path = tmp / f"{name}-in.px"
    out_path = tmp / f"{name}-out.px"
    values_path = tmp / f"{name}.json"
    write_px(in_path, src)
    values_path.write_text(json.dumps(values), encoding="utf-8")
    try:
        run_probe(
            probe,
            ["edit-portrait", "retouch", str(in_path), str(out_path), str(values_path), *face_args(face, scale)],
        )
    except RuntimeError as exc:
        diffs.append(f"{name}: {exc}")
        return desk
    phone = read_px(out_path)
    check_pixels(diffs, name, desk, phone, op)
    return desk


def main() -> int:
    parser = make_parser("compare portrait apply to desktop v5.0.3")
    args = parser.parse_args()
    if require_probe(args.probe) is not None:
        return 2
    try:
        setup_desktop(args.desktop)
        from photoCulling.services.cullGrade.editing.portrait import (  # noqa: WPS433
            _face_from_box,
            _neck_mask,
            _retouch_face,
            apply_portrait,
            normalize_portrait,
            portrait_is_off,
        )
    except Exception as exc:  # noqa: BLE001
        print(f"compare failed: {exc}")
        print("TOTAL differences: NOT RUN")
        return 2

    diffs: list[str] = []
    lab = "cvtColor COLOR_RGB2Lab/COLOR_Lab2RGB float32"
    bilateral = "bilateralFilter"
    spots = "medianBlur, GaussianBlur"
    try:
        with tempfile.TemporaryDirectory(prefix="fpk-portrait-") as folder:
            tmp = Path(folder)
            cases = [
                ("clamp", {"faceBrighten": 240, "eyeBags": -8, "doubleChin": 90}),
                ("zero", {"faceBrighten": 0, "strength": 100}),
                ("on", {"faceBrighten": 20}),
                ("strength0", {"faceBrighten": 100, "strength": 0}),
                ("half", {"faceBrighten": 50.5, "eyeBags": 51.5, "strength": " 40.6\n"}),
                ("bools", {"eyeBags": True, "faceBrighten": False, "teethWhiten": "nan"}),
                ("null-strength", {"neckBrighten": 10, "strength": None}),
                ("empty", {}),
                ("not-dict", None),
                ("list", []),
                ("text", "nope"),
                ("bad", {"blemishes": "nope", "removeShine": {"a": 1}}),
            ]
            for name, raw in cases:
                check_norm(diffs, name, raw, args.probe, normalize_portrait, portrait_is_off, tmp)
            inf_path = tmp / "inf.json"
            inf_path.write_text(json.dumps({"strength": "inf"}), encoding="utf-8")
            desk_inf = False
            try:
                normalize_portrait({"strength": "inf"})
            except OverflowError:
                desk_inf = True
            probe_inf = False
            try:
                run_probe(args.probe, ["edit-portrait", "normalize", str(inf_path)])
            except RuntimeError:
                probe_inf = True
            if desk_inf != probe_inf:
                diffs.append(f"inf: desktop overflow {desk_inf} probe overflow {probe_inf}")

            neck_cases = [
                ("neck-test", 520, 420, 140, 120, 160, 200),
                ("neck-small", 80, 90, 10, 8, 40, 48),
                ("neck-corner", 200, 180, 0, 0, 64, 70),
            ]
            for name, rows, cols, x, y, w, h in neck_cases:
                desk = _neck_mask((rows, cols), (x, y, w, h))
                out = tmp / f"{name}.px"
                try:
                    run_probe(
                        args.probe,
                        ["edit-portrait", "neck", str(rows), str(cols), str(x), str(y), str(w), str(h), str(out)],
                    )
                except RuntimeError as exc:
                    diffs.append(f"{name}: {exc}")
                    continue
                phone = read_px(out)
                if desk.shape != phone.shape:
                    diffs.append(f"{name}: shape {desk.shape} != {phone.shape}")
                else:
                    check_f32(diffs, name, desk, phone)

            box = (140, 150, 160, 200)
            face = _face_from_box(box)
            frame = skin(520, 420)
            bright = run_retouch(
                diffs, "faceBrighten", frame, {"faceBrighten": 100}, face, 1.0, lab, args.probe, _retouch_face,
                normalize_portrait, tmp,
            )
            if int(bright[250, 220, 0]) <= int(frame[250, 220, 0]):
                diffs.append("faceBrighten: desktop did not lift the centre")

            neck_face = _face_from_box((140, 120, 160, 200))
            neck = run_retouch(
                diffs, "neckBrighten", frame, {"neckBrighten": 100}, neck_face, 1.0, lab, args.probe, _retouch_face,
                normalize_portrait, tmp,
            )
            if int(neck[150, 220, 0]) != 168 or int(neck[380, 220, 0]) <= 168:
                diffs.append("neckBrighten: desktop neck/forehead check failed")

            mouth_x = int(face.mouth_a[0] + face.mouth_b[0]) // 2
            mouth_y = int(face.mouth_a[1] + face.mouth_b[1]) // 2
            teeth = frame.copy()
            teeth[mouth_y - 4 : mouth_y + 4, mouth_x - 14 : mouth_x + 14] = (242, 232, 150)
            whitened = run_retouch(
                diffs, "teethWhiten", teeth, {"teethWhiten": 100}, face, 1.0, lab, args.probe, _retouch_face,
                normalize_portrait, tmp,
            )
            was = int(teeth[mouth_y, mouth_x, 0]) - int(teeth[mouth_y, mouth_x, 2])
            now = int(whitened[mouth_y, mouth_x, 0]) - int(whitened[mouth_y, mouth_x, 2])
            if now >= was:
                diffs.append("teethWhiten: desktop did not pull yellow")

            speck = frame.copy()
            speck[257:263, 207:213] = (108, 66, 58)
            cleared = run_retouch(
                diffs, "blemishes", speck, {"blemishes": 100}, face, 1.0, spots, args.probe, _retouch_face,
                normalize_portrait, tmp,
            )
            if int(cleared[260, 210, 0]) <= 108:
                diffs.append("blemishes: desktop did not lift the speck")

            run_retouch(
                diffs, "faceSmoothen", frame, {"faceSmoothen": 70}, face, 1.0, bilateral, args.probe, _retouch_face,
                normalize_portrait, tmp,
            )
            shine = frame.copy()
            shine[230:270, 200:250] = (250, 250, 248)
            run_retouch(
                diffs, "removeShine", shine, {"removeShine": 80}, face, 1.0, lab, args.probe, _retouch_face,
                normalize_portrait, tmp,
            )
            eyes = frame.copy()
            eyes[220:242, 175:205] = (230, 230, 230)
            eyes[220:242, 235:265] = (230, 230, 230)
            eyes[245:262, 175:205] = (120, 90, 80)
            eyes[245:262, 235:265] = (120, 90, 80)
            run_retouch(
                diffs, "eyes", eyes, {"eyeBrighten": 100, "eyeBags": 60}, face, 1.0, lab, args.probe, _retouch_face,
                normalize_portrait, tmp,
            )
            run_retouch(
                diffs, "teethBrighten", teeth, {"teethBrighten": 90}, face, 1.0, lab, args.probe, _retouch_face,
                normalize_portrait, tmp,
            )
            run_retouch(
                diffs, "neckSmoothen", frame, {"neckSmoothen": 80}, neck_face, 1.0, bilateral, args.probe,
                _retouch_face, normalize_portrait, tmp,
            )

            tilted = type(face)(
                (80, 90, 180, 220),
                (120.5, 170.25),
                (210.5, 176.0),
                (170.0, 210.0),
                (130.0, 250.0),
                (200.0, 262.5),
            )
            mixed = skin(640, 520)
            mx = int((tilted.mouth_a[0] + tilted.mouth_b[0]) / 2)
            my = int((tilted.mouth_a[1] + tilted.mouth_b[1]) / 2)
            mixed[my - 5 : my + 6, mx - 16 : mx + 16] = (240, 220, 140)
            mixed[int(tilted.eye_a[1]) - 6 : int(tilted.eye_a[1]) + 6, int(tilted.eye_a[0]) - 10 : int(tilted.eye_a[0]) + 10] = (236, 236, 236)
            mixed[300:312, 160:172] = (90, 50, 45)
            run_retouch(
                diffs,
                "all",
                mixed,
                {
                    "blemishes": 40,
                    "faceBrighten": 30,
                    "faceSmoothen": 50,
                    "removeShine": 25,
                    "eyeBrighten": 70,
                    "eyeBags": 35,
                    "teethBrighten": 60,
                    "teethWhiten": 80,
                    "neckBrighten": 45,
                    "neckSmoothen": 55,
                },
                tilted,
                65 / 100.0,
                f"{bilateral}, {spots}, {lab}",
                args.probe,
                _retouch_face,
                normalize_portrait,
                tmp,
            )

            big = skin(1300, 1000)
            big_face = _face_from_box((40, 40, 640, 640))
            by = int(big_face.eye_a[1])
            bx = int(big_face.eye_a[0])
            big[by - 2 : by + 3, bx - 2 : bx + 3] = (80, 40, 36)
            run_retouch(
                diffs,
                "work-scale",
                big,
                {"faceSmoothen": 100, "blemishes": 100},
                big_face,
                1.0,
                f"{bilateral}, {spots}",
                args.probe,
                _retouch_face,
                normalize_portrait,
                tmp,
            )

            def check_apply(name: str, frame_in: np.ndarray, values, op: str) -> None:
                desk_img = apply_portrait(Image.fromarray(frame_in, "RGB"), values)
                desk_px = np.asarray(desk_img)
                in_path = tmp / f"{name}-in.px"
                out_path = tmp / f"{name}-out.px"
                values_path = tmp / f"{name}.json"
                write_px(in_path, frame_in)
                values_path.write_text(json.dumps(values), encoding="utf-8")
                run_probe(args.probe, ["edit-portrait", "apply", str(in_path), str(out_path), str(values_path)])
                phone = read_px(out_path)
                check_pixels(diffs, name, desk_px, phone, op)

            check_apply("apply-off", frame, {"faceBrighten": 0, "strength": 100}, "skipped")
            check_apply("apply-strength0", frame, {"faceBrighten": 100, "strength": 0}, "skipped")
            check_apply("apply-null", frame, None, "skipped")
            try:
                check_apply("apply-flat", frame, {"faceBrighten": 100}, lab)
            except RuntimeError as exc:
                diffs.append(f"apply-flat: {exc}")

            if args.photos and Path(args.photos).is_file():
                photo = np.asarray(Image.open(args.photos).convert("RGB"))
                try:
                    check_apply(
                        "apply-photo",
                        photo,
                        {"faceBrighten": 40, "faceSmoothen": 30, "strength": 80},
                        f"{bilateral}, {lab}",
                    )
                except RuntimeError as exc:
                    diffs.append(f"apply-photo: {exc}")
    except Exception as exc:  # noqa: BLE001
        print(f"compare failed: {exc}")
        print("TOTAL differences: NOT RUN")
        return 2
    return print_total(diffs)


if __name__ == "__main__":
    raise SystemExit(main())
