"""Desktop scene_map people-parts model against fpk_probe edit-people-parts.

The model file is --models (a people-parts.fpkm file, or a directory that contains one).
FPK_PEOPLE_MODEL is set to that file for both sides. CULL_ORT_EP and V3_ORT_EP are cpu.

Float32 probability maps are bit-exact. A missing or checksum-rejected model is Python
None on both sides ("none"), which is not a probability-map compare.

  python engine-tests/compare_people_parts.py --desktop <v5.0.3>/resources/django --probe <fpk_probe> --models <people-parts.fpkm> [--photos <dir>]
"""

from __future__ import annotations

import hashlib
import os
import sys
import tempfile
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent))

from edit_compare_common import (  # noqa: E402
    check_f32,
    iter_photos,
    make_parser,
    not_run,
    print_total,
    read_px,
    require_probe,
    run_probe,
    setup_desktop,
    write_px,
)


MANIFEST_KEYS = (
    "fileName",
    "sourceUrl",
    "sourceSha256",
    "sha256",
    "licence",
    "inputSize",
    "inputLayout",
    "inputScaling",
    "inputScalingSource",
)


def model_file(path: Path | None) -> Path | None:
    if path is None:
        return None
    path = Path(path)
    if path.is_file():
        return path
    packed = path / "people-parts.fpkm"
    if packed.is_file():
        return packed
    return None


def parse_manifest(text: str) -> dict:
    row = {}
    for line in text.splitlines():
        if not line.strip():
            continue
        key, _, value = line.partition(" ")
        row[key] = value
    return row


def load_rgb(path: Path) -> np.ndarray:
    if path.suffix.lower() == ".px":
        return read_px(path)
    import cv2

    bgr = cv2.imread(str(path), cv2.IMREAD_COLOR)
    if bgr is None:
        raise RuntimeError(f"could not read {path}")
    return cv2.cvtColor(bgr, cv2.COLOR_BGR2RGB)


def check_manifest(diffs: list[str], probe) -> None:
    from photoCulling.services.cullGrade.editing import scene_map

    desk = scene_map.manifest()["peopleParts"]
    phone = parse_manifest(run_probe(probe, ["edit-people-parts", "manifest"]))
    for key in MANIFEST_KEYS:
        if key not in phone:
            diffs.append(f"manifest {key}: missing on probe")
            continue
        left = desk[key]
        right = int(phone[key]) if key == "inputSize" else phone[key]
        if left != right:
            diffs.append(f"manifest {key}: {left!r} != {right!r}")


def check_find(diffs: list[str], probe) -> None:
    from photoCulling.services.cullGrade.editing import scene_map

    desk = scene_map._find_model()
    line = run_probe(probe, ["edit-people-parts", "find"]).strip()
    if line == "none":
        phone = None
    elif line.startswith("path "):
        phone = Path(line[5:])
    else:
        diffs.append(f"find: probe line {line!r}")
        return
    if (desk is None) != (phone is None):
        diffs.append(f"find: desktop {desk} probe {phone}")
        return
    if desk is not None and Path(desk).resolve() != Path(phone).resolve():
        diffs.append(f"find: {desk} != {phone}")


def check_infer(diffs: list[str], probe, name: str, image: np.ndarray, src: Path, out: Path, flag: str) -> None:
    from photoCulling.services.cullGrade.editing import scene_map

    providers = ["CPUExecutionProvider"] if flag == "cpu" else None
    desk = scene_map._infer(np.ascontiguousarray(image), providers)
    args = ["edit-people-parts", "infer", str(src), str(out)]
    if flag == "cpu":
        args.append("cpu")
    line = run_probe(probe, args).strip()
    label = f"{name}/{flag or 'default'}"
    if desk is None:
        if line != "none":
            diffs.append(f"{label}: desktop None, probe {line!r}")
        else:
            print(f"{label}: none")
        return
    if desk.dtype != np.float32:
        diffs.append(f"{label}: desktop dtype {desk.dtype}")
        return
    if line == "none":
        diffs.append(f"{label}: desktop {tuple(desk.shape)} float32, probe none")
        return
    parts = line.split()
    if len(parts) != 4 or parts[0] != "f32":
        diffs.append(f"{label}: probe line {line!r}")
        return
    shape = tuple(int(part) for part in parts[1:])
    if shape != tuple(desk.shape):
        diffs.append(f"{label}: shape {tuple(desk.shape)} != {shape}")
        return
    phone = read_px(out)
    if tuple(phone.shape) != tuple(desk.shape):
        diffs.append(f"{label}: px shape {tuple(phone.shape)} != {tuple(desk.shape)}")
        return
    check_f32(diffs, label, desk, phone)


def synthetics(folder: Path) -> list[tuple[str, Path]]:
    gradient = np.zeros((17, 13, 3), np.uint8)
    gradient[..., 0] = np.arange(17, dtype=np.uint8)[:, None]
    gradient[..., 1] = np.arange(13, dtype=np.uint8)[None, :]
    gradient[..., 2] = 200
    yy, xx = np.mgrid[0:256, 0:256]
    square = np.stack([(xx * 3) % 256, (yy * 5) % 256, ((xx + yy) * 7) % 256], axis=2).astype(np.uint8)
    floats = np.zeros((9, 7, 3), np.float32)
    floats[..., 0] = 10
    floats[..., 1] = 128.5
    floats[..., 2] = 255
    doubles = np.zeros((5, 6, 3), np.float64)
    doubles[..., 0] = 127.1
    doubles[..., 1] = 1e-8
    doubles[..., 2] = 255.7
    written = []
    for name, array in (
        ("gradient-u8", gradient),
        ("square-u8", square),
        ("small-f32", floats),
        ("small-f64", doubles),
    ):
        path = folder / f"{name}.px"
        write_px(path, array)
        written.append((name, path))
    return written


def main() -> int:
    parser = make_parser("people-parts model: desktop scene_map._infer against edit-people-parts")
    args = parser.parse_args()
    missing = require_probe(args.probe)
    if missing is not None:
        return missing
    packed = model_file(args.models)
    if packed is None:
        return not_run("people-parts.fpkm was not given (--models as the file or its directory)")
    setup_desktop(args.desktop)
    from photoCulling.services.cullGrade.editing import scene_map
    from utility.model_store import read_model_bytes

    packed = packed.resolve()
    os.environ["FPK_PEOPLE_MODEL"] = str(packed)
    os.environ["CULL_ORT_EP"] = "cpu"
    os.environ["V3_ORT_EP"] = "cpu"
    digest = hashlib.sha256(read_model_bytes(packed)).hexdigest()
    published = scene_map.manifest()["peopleParts"]["sha256"]
    print(f"checksum: {digest}")
    print(f"manifest sha256: {published}")
    if digest != published:
        print("checksum rejected; _infer returns None until the bytes match the manifest")
    diffs: list[str] = []
    check_manifest(diffs, args.probe)
    check_find(diffs, args.probe)
    with tempfile.TemporaryDirectory() as temp_name:
        folder = Path(temp_name)
        cases = synthetics(folder)
        if args.photos is not None:
            cases.extend((path.name, path) for path in iter_photos(args.photos))
        first = True
        for name, src in cases:
            try:
                image = load_rgb(src)
            except RuntimeError as err:
                diffs.append(f"{name}: {err}")
                continue
            check_infer(diffs, args.probe, name, image, src, folder / f"{name}-cpu.px", "cpu")
            if first:
                check_infer(diffs, args.probe, name, image, src, folder / f"{name}-default.px", "")
                first = False
    return print_total(diffs)


if __name__ == "__main__":
    raise SystemExit(main())
