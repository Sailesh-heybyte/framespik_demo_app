"""Desktop subject_matte against the edit-subject_matte probe.

The matte is a float32 image. Bit-identical float32 passes. Anything else is
quantized with rint(clip * 255) and judged by the pixel rule. The named op is
cv2.grabCut+GaussianBlur. Keys are exact strings. Face fractions are Python
floats (relative 1e-12).

Each desktop call that can reach GrabCut is preceded by cv2.setRNGSeed(0). That
is the fresh-thread state the port sets immediately before cv2.grabCut.

    python engine-tests/compare_subject_matte.py --desktop <v5.0.3>/resources/django --probe <fpk_probe> [--models <face-detect.fpkm|dir>] [--photos <file-or-dir>]
"""

from __future__ import annotations

import os
import struct
import sys
import tempfile
import types
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent))

from edit_compare_common import (  # noqa: E402
    check_f64,
    check_pixels,
    float64_bits,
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

OP = "cv2.grabCut+GaussianBlur"


def boxes_arg(boxes: list[tuple[float, float, float, float]] | None) -> str:
    if boxes is None:
        return "none"
    if not boxes:
        return "-"
    return ";".join(",".join(float64_bits(part) for part in box) for box in boxes)


def quantize(matte: np.ndarray) -> np.ndarray:
    values = np.clip(np.asarray(matte, dtype=np.float32), 0.0, 1.0)
    return np.rint(values * np.float32(255.0)).astype(np.uint8)


def check_matte(diffs: list[str], name: str, desk: np.ndarray, phone: np.ndarray) -> None:
    if desk.shape != phone.shape:
        diffs.append(f"{name}: shape {desk.shape} != {phone.shape}, op: {OP}")
        return
    if desk.dtype != np.float32 or phone.dtype != np.float32:
        diffs.append(f"{name}: dtype {desk.dtype} != {phone.dtype}, op: {OP}")
        return
    if same_f32(desk, phone):
        return
    check_pixels(diffs, name, quantize(desk), quantize(phone), OP)


def pattern(height: int, width: int) -> np.ndarray:
    y = np.arange(height, dtype=np.int32)[:, None]
    x = np.arange(width, dtype=np.int32)[None, :]
    red = ((x * 17 + y * 3) & 255).astype(np.uint8)
    green = ((x * 5 + y * 13) & 255).astype(np.uint8)
    blue = ((x * 9 + y * 7) & 255).astype(np.uint8)
    stacked = np.stack(
        [
            np.broadcast_to(red, (height, width)),
            np.broadcast_to(green, (height, width)),
            np.broadcast_to(blue, (height, width)),
        ],
        axis=2,
    )
    image = np.ascontiguousarray(stacked)
    image[height // 5 : height * 4 // 5, width // 4 : width * 3 // 4] = (180, 40, 60)
    image[height // 5 : height * 2 // 5, width // 3 : width // 2] = (220, 170, 140)
    return image


def bride() -> np.ndarray:
    pixels = np.zeros((240, 320, 3), np.uint8)
    pixels[:] = (70, 140, 80)
    pixels[40:220, 130:200] = (180, 50, 70)
    pixels[40:90, 150:180] = (200, 150, 120)
    return pixels


def tiny() -> np.ndarray:
    image = np.zeros((4, 6, 3), np.uint8)
    image[:] = (5, 6, 7)
    image[1:3, 2:4] = (250, 10, 10)
    return image


def decode_fpkm(path: Path) -> bytes:
    raw = path.read_bytes()
    if raw[:4] != b"FPKM":
        return raw
    length = struct.unpack("<Q", raw[8:16])[0]
    key = b""
    counter = 0
    while len(key) < 4096:
        key += hashlib_sha(counter)
        counter += 1
    key = np.frombuffer(key[:4096], np.uint8)
    data = np.frombuffer(raw[16 : 16 + length], np.uint8).copy()
    reps = np.resize(key, data.size)
    return (data ^ reps).tobytes()


def hashlib_sha(counter: int) -> bytes:
    import hashlib

    return hashlib.sha256(b"framespik.model-file.v1" + counter.to_bytes(4, "little")).digest()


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


def parse_face_rows(text: str) -> list[tuple[float, float, float, float]]:
    lines = [line.strip() for line in text.splitlines() if line.strip()]
    if not lines or not lines[0].startswith("count "):
        raise RuntimeError("probe face list: " + text[:240])
    count = int(lines[0].split()[1])
    if len(lines) != 1 + count:
        raise RuntimeError(f"probe face list has {len(lines)} lines for count {count}")
    boxes = []
    for line in lines[1:]:
        parts = line.split()
        if len(parts) != 4:
            raise RuntimeError("probe face line " + line)
        boxes.append(tuple(f64_from_hex(part) for part in parts))
    return boxes


def main() -> int:
    parser = make_parser("Compare subject_matte with the desktop.")
    args = parser.parse_args()
    missing = require_probe(args.probe)
    if missing is not None:
        return missing
    setup_desktop(args.desktop)

    import cv2
    from photoCulling.services.cullGrade.editing import subject_matte

    diffs: list[str] = []
    cascade = str(Path(cv2.data.haarcascades) / "haarcascade_frontalface_default.xml")
    people = os.environ.get("FPK_PEOPLE_MODEL", "").strip() or "-"
    model = resolve_model(args.models)
    probe_model = "-"
    if args.models is not None and model is None:
        diffs.append(f"models: face-detect.fpkm not found at {args.models}")

    try:
        from utility.embeddings import album_v3
    except Exception as exc:
        album_v3 = None
        diffs.append(f"album_v3: {exc}")

    if model is not None and album_v3 is not None:
        try:
            import onnxruntime as ort
            from insightface.model_zoo.scrfd import SCRFD

            work = Path(tempfile.mkdtemp(prefix="subject-matte-det-"))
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
            model = None
    if model is None and album_v3 is not None:

        def boom(det_size=None):
            raise RuntimeError("subject_matte compare: SCRFD model is not in use")

        album_v3.init_face_app = boom

    def seed() -> None:
        cv2.setRNGSeed(0)

    def phone_matte(kind: str, image: np.ndarray, px: Path, out: Path, boxes, extra: list[str]) -> np.ndarray:
        write_px(px, image)
        run_probe(args.probe, ["edit-subject_matte", kind, str(px), str(out), boxes_arg(boxes), *extra])
        return read_px(out)

    def compare_grab(name: str, image: np.ndarray, boxes: list[tuple[float, float, float, float]], root: Path) -> None:
        seed()
        desk = subject_matte._grabcut(np.asarray(image), boxes)
        try:
            phone = phone_matte("grabcut", image, root / f"{name}-in.px", root / f"{name}-out.px", boxes, [])
        except RuntimeError as exc:
            diffs.append(f"{name}: probe {exc}")
            return
        check_matte(diffs, name, desk, phone)

    def compare_cut(name: str, image: np.ndarray, boxes, root: Path) -> None:
        seed()
        desk = subject_matte.cut(np.asarray(image), boxes)
        extra = [people, probe_model, cascade] if boxes is None else [people, "-", "-"]
        try:
            phone = phone_matte("cut", image, root / f"{name}-in.px", root / f"{name}-out.px", boxes, extra)
        except RuntimeError as exc:
            diffs.append(f"{name}: probe {exc}")
            return
        check_matte(diffs, name, desk, phone)

    def compare_key(name: str, image: np.ndarray, root: Path) -> None:
        write_px(root / f"{name}-key.px", image)
        desk = subject_matte._key(np.asarray(image))
        phone = run_probe(args.probe, ["edit-subject_matte", "key", str(root / f"{name}-key.px")]).strip()
        if phone != desk:
            diffs.append(f"{name}: key {desk} != {phone}")

    def compare_faces(name: str, image: np.ndarray, root: Path) -> None:
        write_px(root / f"{name}-faces.px", image)
        try:
            desk = subject_matte._faces(np.asarray(image))
        except Exception as exc:
            diffs.append(f"{name}: desktop faces raised {exc}")
            return
        try:
            text = run_probe(
                args.probe,
                ["edit-subject_matte", "faces", str(root / f"{name}-faces.px"), probe_model, cascade],
            )
            phone = parse_face_rows(text)
        except RuntimeError as exc:
            diffs.append(f"{name}: probe {exc}")
            return
        if len(desk) != len(phone):
            diffs.append(f"{name}: count {len(desk)} != {len(phone)}")
            return
        for index, (left, right) in enumerate(zip(desk, phone)):
            check_f64(diffs, f"{name} face {index}", left, right)

    bride_image = bride()
    bride_box = [(150 / 320, 40 / 240, 30 / 320, 50 / 240)]
    tiny_image = tiny()
    tiny_box = [(0.2, 0.1, 0.4, 0.6)]
    noise = pattern(120, 160)
    noise_box = [(0.25, 0.2, 0.5, 0.6)]

    with tempfile.TemporaryDirectory(prefix="subject-matte-") as folder:
        root = Path(folder)
        compare_key("bride", bride_image, root)
        compare_key("bride-f32", bride_image.astype(np.float32), root)
        compare_key("bride-f64", bride_image.astype(np.float64), root)
        compare_key("tiny", tiny_image, root)
        half = tiny_image.astype(np.float32) / np.float32(255.0)
        half[0, 0, 0] = np.float32(0.5)
        compare_key("half-as-uint8", (np.clip(half, 0, 1) * 255).astype(np.uint8), root)

        compare_grab("bride", bride_image, bride_box, root)
        compare_grab("empty", bride_image, [], root)
        compare_grab("full", bride_image, [(0.0, 0.0, 1.0, 1.0)], root)
        compare_grab("two", bride_image, [(0.1, 0.1, 0.4, 0.5), (0.8, 0.8, 0.02, 0.02)], root)
        negative = np.empty((40, 50, 3), np.uint8)
        negative[:] = (10, 20, 30)
        compare_grab("negative", negative, [(-0.5, -0.2, 0.3, 0.4)], root)
        compare_grab("tiny", tiny_image, tiny_box, root)
        compare_grab("noise", noise, noise_box, root)
        wide = pattern(80, 600)
        compare_grab("wide", wide, [(0.4, 0.2, 0.15, 0.5)], root)

        compare_cut("cut-bride", bride_image, bride_box, root)
        compare_cut("cut-float", bride_image.astype(np.float32) / np.float32(255.0), bride_box, root)
        compare_cut("cut-half", half, tiny_box, root)
        compare_cut("cut-f64", bride_image.astype(np.float64) / 255.0, bride_box, root)
        compare_cut("cut-empty", bride_image, [], root)
        compare_cut("cut-none-bride", bride_image, None, root)
        compare_cut("cut-none-noise", noise, None, root)

        compare_faces("faces-bride", bride_image, root)
        compare_faces("faces-noise", noise, root)
        compare_faces("faces-flat", np.full((80, 96, 3), 140, np.uint8), root)

        seed()
        desk_first = subject_matte.cut(bride_image, None)
        seed()
        desk_hit = subject_matte.cut(bride_image, None)
        subject_matte.forget()
        seed()
        desk_again = subject_matte.cut(bride_image, None)
        cache_in = root / "cache-in.px"
        write_px(cache_in, bride_image)
        try:
            run_probe(
                args.probe,
                [
                    "edit-subject_matte",
                    "cache",
                    str(cache_in),
                    str(root / "cache1.px"),
                    str(root / "cache2.px"),
                    str(root / "cache3.px"),
                    people,
                    probe_model,
                    cascade,
                ],
            )
        except RuntimeError as exc:
            diffs.append(f"cache: probe {exc}")
        else:
            check_matte(diffs, "cache first", desk_first, read_px(root / "cache1.px"))
            check_matte(diffs, "cache hit", desk_hit, read_px(root / "cache2.px"))
            check_matte(diffs, "cache after forget", desk_again, read_px(root / "cache3.px"))

        forget_text = run_probe(args.probe, ["edit-subject_matte", "forget"]).strip()
        subject_matte.forget()
        if forget_text != "ok":
            diffs.append(f"forget: {forget_text}")

        if args.photos is not None:
            for photo in iter_photos(args.photos):
                bgr = cv2.imread(str(photo), cv2.IMREAD_COLOR)
                if bgr is None:
                    diffs.append(f"{photo.name}: could not read")
                    continue
                rgb = cv2.cvtColor(bgr, cv2.COLOR_BGR2RGB)
                compare_key(f"key {photo.name}", rgb, root)
                compare_faces(f"faces {photo.name}", rgb, root)
                compare_cut(f"cut {photo.name}", rgb, None, root)

    return print_total(diffs)


if __name__ == "__main__":
    sys.exit(main())
