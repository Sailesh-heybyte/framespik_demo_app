"""Desktop portrait.detect_faces against the edit-portrait-faces probe.

Boxes are integers and must match exactly. Landmark points are Python floats,
so they use the float64 relative tolerance. This module does not return pixels.

    python engine-tests/compare_portrait_faces.py --desktop <v5.0.3>/resources/django --probe <fpk_probe> [--models <face-detect.fpkm|dir>] [--photos <file-or-dir>]

Without --models, both sides take the Haar fallback (the desktop SCRFD call is
made to fail). With --models, both sides run that same face-detect file.
"""

from __future__ import annotations

import hashlib
import struct
import sys
import tempfile
import types
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent))

from edit_compare_common import (  # noqa: E402
    check_f64,
    float64_bits,
    iter_photos,
    make_parser,
    print_total,
    require_probe,
    run_probe,
    setup_desktop,
    write_px,
)

POINTS = ("eye_a", "eye_b", "nose", "mouth_a", "mouth_b")

CLIP_CASES = (
    (0.0, 0.0, 40.0, 40.0, 100, 100),
    (-5.2, -1.6, 50.0, 50.0, 100, 100),
    (10.5, 10.5, 31.5, 40.0, 200, 200),
    (1.5, 2.5, 40.0, 40.0, 100, 100),
    (0.5, 0.5, 31.2, 31.2, 80, 80),
    (70.0, 70.0, 40.0, 40.0, 100, 100),
    (0.0, 0.0, 31.4, 100.0, 100, 100),
    (10.5, -3.5, 50.5, 40.5, 100, 80),
    (32.5, 33.5, 40.0, 40.0, 200, 200),
    (-1.5, -0.5, 80.0, 80.0, 100, 100),
    (0.5, 1.5, 31.0, 40.0, 64, 64),
)

BOX_CASES = (
    (10, 20, 100, 80),
    (0, 0, 32, 32),
    (1, 1, 40, 50),
    (-4, 8, 90, 70),
    (5, 5, 31, 80),
)


def decode_fpkm(path: Path) -> bytes:
    raw = path.read_bytes()
    if raw[:4] != b"FPKM":
        return raw
    length = struct.unpack("<Q", raw[8:16])[0]
    key = b""
    counter = 0
    while len(key) < 4096:
        key += hashlib.sha256(b"framespik.model-file.v1" + counter.to_bytes(4, "little")).digest()
        counter += 1
    key = np.frombuffer(key[:4096], np.uint8)
    data = np.frombuffer(raw[16 : 16 + length], np.uint8).copy()
    reps = np.resize(key, data.size)
    return (data ^ reps).tobytes()


def resolve_model(path: Path | None) -> Path | None:
    if path is None:
        return None
    if path.is_file():
        return path
    if path.is_dir():
        candidate = path / "face-detect.fpkm"
        if candidate.is_file():
            return candidate
    return None


def f64_from_hex(text: str) -> float:
    return struct.unpack("<d", bytes.fromhex(text))[0]


def parse_faces(text: str) -> list[dict]:
    lines = [line.strip() for line in text.splitlines() if line.strip()]
    if not lines or not lines[0].startswith("count "):
        raise RuntimeError("probe face list: " + text[:240])
    count = int(lines[0].split()[1])
    if len(lines) != 1 + count * 6:
        raise RuntimeError(f"probe face list has {len(lines)} lines for count {count}")
    faces = []
    for index in range(count):
        base = 1 + index * 6
        rows = [lines[base + offset].split() for offset in range(6)]
        if rows[0][:2] != [str(index), "box"] or len(rows[0]) != 6:
            raise RuntimeError("probe box line " + lines[base])
        face = {"box": [int(part) for part in rows[0][2:6]]}
        for point, row in zip(POINTS, rows[1:]):
            if row[:2] != [str(index), point] or len(row) != 4:
                raise RuntimeError("probe point line " + " ".join(row))
            face[point] = (f64_from_hex(row[2]), f64_from_hex(row[3]))
        faces.append(face)
    return faces


def desk_face(face) -> dict:
    return {
        "box": [int(part) for part in face.box],
        "eye_a": (float(face.eye_a[0]), float(face.eye_a[1])),
        "eye_b": (float(face.eye_b[0]), float(face.eye_b[1])),
        "nose": (float(face.nose[0]), float(face.nose[1])),
        "mouth_a": (float(face.mouth_a[0]), float(face.mouth_a[1])),
        "mouth_b": (float(face.mouth_b[0]), float(face.mouth_b[1])),
    }


def compare_face_lists(diffs: list[str], name: str, desk: list[dict], phone: list[dict]) -> None:
    if len(desk) != len(phone):
        diffs.append(f"{name}: count {len(desk)} != {len(phone)}")
    for index, (left, right) in enumerate(zip(desk, phone)):
        if left["box"] != right["box"]:
            diffs.append(f"{name} face {index} box {left['box']} != {right['box']}")
        for point in POINTS:
            check_f64(diffs, f"{name} face {index} {point}", left[point], right[point])


def probe_faces(probe: str, args: list[str]) -> list[dict]:
    return parse_faces(run_probe(probe, args))


def load_rgb(path: Path) -> np.ndarray:
    import cv2

    bgr = cv2.imread(str(path), cv2.IMREAD_COLOR)
    if bgr is None:
        raise RuntimeError(f"could not read {path}")
    return cv2.cvtColor(bgr, cv2.COLOR_BGR2RGB)


def ramp(height: int, width: int) -> np.ndarray:
    yy = (np.arange(height, dtype=np.int32)[:, None] * 3) & 255
    xx = (np.arange(width, dtype=np.int32)[None, :] * 5) & 255
    red = np.broadcast_to(xx, (height, width)).astype(np.uint8)
    green = np.broadcast_to(yy, (height, width)).astype(np.uint8)
    blue = ((red.astype(np.int16) + green.astype(np.int16)) // 2).astype(np.uint8)
    return np.ascontiguousarray(np.stack([red, green, blue], axis=2))


def main() -> int:
    parser = make_parser("Compare portrait face boxes with the desktop.")
    args = parser.parse_args()
    missing = require_probe(args.probe)
    if missing is not None:
        return missing
    setup_desktop(args.desktop)

    import cv2
    from photoCulling.services.cullGrade.editing import portrait
    from utility.embeddings import album_v3

    diffs: list[str] = []
    cascade = str(Path(cv2.data.haarcascades) / "haarcascade_frontalface_default.xml")
    model = resolve_model(args.models)
    if args.models is not None and model is None:
        diffs.append(f"models: face-detect.fpkm not found at {args.models}")

    def force_haar() -> None:
        def boom(det_size=None):
            raise RuntimeError("portrait_faces compare: SCRFD model is not in use")

        album_v3.init_face_app = boom

    probe_model = "-"
    if model is not None:
        try:
            import onnxruntime as ort
            from insightface.model_zoo.scrfd import SCRFD

            work = Path(tempfile.mkdtemp(prefix="portrait-faces-"))
            det_path = work / "det.onnx"
            det_path.write_bytes(decode_fpkm(model))
            detector = SCRFD(
                model_file=str(det_path),
                session=ort.InferenceSession(str(det_path), providers=["CPUExecutionProvider"]),
            )
            detector.prepare(0, input_size=(640, 640), det_thresh=0.5)
            album_v3.init_face_app = lambda det_size=None: types.SimpleNamespace(
                det_model=detector, landmarks=None, models={}
            )
            probe_model = str(model)
        except Exception as exc:
            diffs.append(f"models: SCRFD stub failed ({exc})")
            force_haar()
    else:
        force_haar()

    text = run_probe(args.probe, ["edit-portrait-faces", "constants"])
    parts = text.split()
    if len(parts) != 3 or int(parts[0]) != portrait.DETECT_EDGE or int(parts[1]) != portrait.MIN_FACE:
        diffs.append(f"constants: {text.strip()} != {portrait.DETECT_EDGE} {portrait.MIN_FACE}")
    else:
        check_f64(diffs, "SCORE_KEEP", portrait.SCORE_KEEP, f64_from_hex(parts[2]))

    for case in CLIP_CASES:
        desk = portrait._clip_box(*case)
        phone_text = run_probe(
            args.probe,
            [
                "edit-portrait-faces",
                "clip",
                float64_bits(case[0]),
                float64_bits(case[1]),
                float64_bits(case[2]),
                float64_bits(case[3]),
                str(case[4]),
                str(case[5]),
            ],
        ).strip()
        label = f"clip_box{case}"
        if desk is None:
            if phone_text != "none":
                diffs.append(f"{label}: phone {phone_text}")
        elif phone_text == "none":
            diffs.append(f"{label}: phone none, desktop {list(desk)}")
        else:
            try:
                phone_box = [int(part) for part in phone_text.split()]
            except ValueError:
                diffs.append(f"{label}: phone {phone_text}")
                continue
            if phone_box != list(desk):
                diffs.append(f"{label}: desktop {list(desk)} phone {phone_box}")

    for box in BOX_CASES:
        desk = desk_face(portrait._face_from_box(box))
        phone = probe_faces(
            args.probe,
            ["edit-portrait-faces", "from-box", str(box[0]), str(box[1]), str(box[2]), str(box[3])],
        )
        compare_face_lists(diffs, f"face_from_box{box}", [desk], phone)

    def compare_detect(name: str, rgb: np.ndarray, px: Path) -> None:
        write_px(px, rgb)
        try:
            desk = [desk_face(face) for face in portrait.detect_faces(rgb)]
            desk_raised = False
        except Exception:
            desk = []
            desk_raised = True
        try:
            phone = probe_faces(
                args.probe, ["edit-portrait-faces", "detect", str(px), probe_model, cascade]
            )
            phone_raised = False
        except RuntimeError:
            phone = []
            phone_raised = True
        if desk_raised or phone_raised:
            diffs.append(f"{name}: desktop raised {desk_raised}, phone raised {phone_raised}")
            return
        compare_face_lists(diffs, name, desk, phone)

    def compare_haar(name: str, rgb: np.ndarray, back: float, shape: tuple[int, int], px: Path) -> None:
        write_px(px, rgb)
        desk = [desk_face(face) for face in portrait._haar_faces(rgb, back, shape)]
        phone = probe_faces(
            args.probe,
            [
                "edit-portrait-faces",
                "haar",
                str(px),
                float64_bits(back),
                str(shape[0]),
                str(shape[1]),
                cascade,
            ],
        )
        compare_face_lists(diffs, name, desk, phone)

    with tempfile.TemporaryDirectory(prefix="portrait-faces-px-") as folder:
        root = Path(folder)
        empty_h = np.zeros((0, 10, 3), np.uint8)
        empty_w = np.zeros((10, 0, 3), np.uint8)
        compare_detect("detect empty height", empty_h, root / "empty-h.px")
        compare_detect("detect empty width", empty_w, root / "empty-w.px")

        thin = np.zeros((1, 10000, 3), np.uint8)
        thin_px = root / "thin.px"
        write_px(thin_px, thin)

        def desk_thin() -> None:
            portrait.detect_faces(thin)

        def phone_thin() -> None:
            run_probe(args.probe, ["edit-portrait-faces", "detect", str(thin_px), probe_model, cascade])

        desk_err = phone_err = False
        try:
            desk_thin()
        except Exception:
            desk_err = True
        try:
            phone_thin()
        except RuntimeError:
            phone_err = True
        if desk_err and phone_err:
            pass
        else:
            diffs.append(f"detect 1x10000 resize: desktop raised {desk_err}, phone raised {phone_err}")

        flat = np.full((80, 96, 3), 140, np.uint8)
        tall = ramp(1200, 2000)
        compare_detect("detect 80x96", flat, root / "flat.px")
        compare_detect("detect 1200x2000", tall, root / "ramp.px")
        compare_haar("haar 80x96", flat, 1.0, (80, 96), root / "flat-haar.px")
        compare_haar("haar 1200x2000 back 1.25", tall, 1.25, (1200, 2000), root / "ramp-haar.px")

        if args.photos is not None:
            for photo in iter_photos(args.photos):
                try:
                    rgb = load_rgb(photo)
                except Exception as exc:
                    diffs.append(f"{photo.name}: {exc}")
                    continue
                px = root / (photo.stem + ".px")
                compare_detect(f"detect {photo.name}", rgb, px)
                height, width = rgb.shape[:2]
                compare_haar(f"haar {photo.name}", rgb, 1.0, (height, width), root / (photo.stem + "-haar.px"))

    return print_total(diffs)


if __name__ == "__main__":
    sys.exit(main())
