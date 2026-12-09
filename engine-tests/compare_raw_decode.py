"""Desktop raw_decode.py against fpk_probe edit-raw_decode.

read_white and decode run on each raw photo. decode runs once with max_edge
None and once at 2048 (half-size when the long edge is at least 4096, then
cv2.resize INTER_AREA when the oriented frame is still larger). Pass
--max-edge to replace that list. Use --max-edge none for the full frame only.

camera_rgb is float32 and must be bit-exact. as_shot_neutral and color_matrix
are float64, relative tolerance 1e-12.
"""

from __future__ import annotations

import sys
import tempfile
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent))

from edit_compare_common import (
    check_f64,
    iter_photos,
    le_hex,
    make_parser,
    not_run,
    print_total,
    read_px,
    require_probe,
    run_probe,
    setup_desktop,
)

RAW_SUFFIXES = {
    ".cr2",
    ".cr3",
    ".crw",
    ".nef",
    ".nrw",
    ".arw",
    ".srf",
    ".sr2",
    ".dng",
    ".raf",
    ".rw2",
    ".rwl",
    ".orf",
    ".pef",
    ".raw",
    ".srw",
    ".3fr",
    ".fff",
    ".iiq",
    ".erf",
    ".mos",
    ".mrw",
    ".x3f",
    ".kdc",
}


def raw_photos(path: Path):
    for photo in iter_photos(path):
        if photo.suffix.lower() in RAW_SUFFIXES:
            yield photo


def hex_f64(text: str) -> np.ndarray:
    blob = bytes.fromhex(text.strip())
    if len(blob) % 8:
        raise ValueError("float64 hex length")
    return np.frombuffer(blob, dtype="<f8").copy()


def parse_meta(text: str):
    neutral = matrix = None
    for line in text.splitlines():
        if line.startswith("neutral "):
            neutral = line.split(" ", 1)[1].strip()
        elif line.startswith("matrix "):
            matrix = line.split(" ", 1)[1].strip()
    if neutral is None or matrix is None:
        raise RuntimeError(f"probe meta missing:\n{text}")
    return neutral, matrix


def check_matrix(diffs: list[str], name: str, desk, phone_hex: str) -> None:
    if desk is None and phone_hex == "none":
        return
    if desk is None or phone_hex == "none":
        diffs.append(f"{name}: color_matrix {desk is None} vs {phone_hex == 'none'}")
        return
    phone = hex_f64(phone_hex)
    if phone.size != 9:
        diffs.append(f"{name}: color_matrix hex count {phone.size}")
        return
    check_f64(diffs, name, np.asarray(desk, dtype=np.float64).reshape(3, 3), phone.reshape(3, 3))


def check_neutral(diffs: list[str], name: str, desk, phone_hex: str) -> None:
    phone = hex_f64(phone_hex)
    check_f64(diffs, name, np.asarray(desk, dtype=np.float64).reshape(3), phone.reshape(3))


def check_camera(diffs: list[str], name: str, desk, phone, op: str) -> None:
    left = np.asarray(desk)
    right = np.asarray(phone)
    if left.shape != right.shape:
        diffs.append(f"{name}: shape {left.shape} != {right.shape}, op: {op}")
        return
    if left.dtype != np.float32 or right.dtype != np.float32:
        diffs.append(f"{name}: dtype {left.dtype} vs {right.dtype}, op: {op}")
        return
    packed_l = np.ascontiguousarray(left)
    packed_r = np.ascontiguousarray(right)
    if packed_l.tobytes() == packed_r.tobytes():
        return
    bits_l = packed_l.view(np.uint32)
    bits_r = packed_r.view(np.uint32)
    n = int(np.count_nonzero(bits_l != bits_r))
    both = np.isfinite(packed_l) & np.isfinite(packed_r)
    worst = float(np.max(np.abs(packed_l[both].astype(np.float64) - packed_r[both].astype(np.float64)))) if np.any(both) else 0.0
    diffs.append(f"{name}: float32 bits differ, max abs {worst}, {n} values, op: {op}")


def edge_value(token: str):
    if token == "none":
        return None
    return int(token)


def op_for(token: str) -> str:
    if token == "none":
        return "LibRaw postprocess output_color=raw output_bps=16"
    return "LibRaw postprocess + cv2.resize INTER_AREA"


def main() -> int:
    parser = make_parser("raw_decode vs desktop v5.0.3")
    parser.add_argument(
        "--max-edge",
        action="append",
        default=None,
        help="none or an integer. Repeat to add an edge. Default: none and 2048.",
    )
    args = parser.parse_args()
    missing = require_probe(args.probe)
    if missing is not None:
        return missing
    if args.photos is None:
        return not_run("no --photos")
    setup_desktop(args.desktop)
    from photoCulling.services.cullGrade.editing.camera_raw.raw_decode import decode, read_white

    photos = list(raw_photos(args.photos))
    if not photos:
        return not_run(f"no raw photos in {args.photos}")
    edges = args.max_edge or ["none", "2048"]
    diffs: list[str] = []
    for photo in photos:
        try:
            desk_white = read_white(photo)
        except Exception as error:
            desk_white_error = f"{type(error).__name__}: {error}"
            desk_white = None
        else:
            desk_white_error = None
        try:
            phone_text = run_probe(args.probe, ["edit-raw_decode", "white", str(photo)])
        except Exception as error:
            phone_error = str(error)
            phone_text = None
        else:
            phone_error = None
        label = f"{photo.name} read_white"
        if desk_white_error or phone_error:
            if desk_white_error and phone_error:
                print(f"{label}: both raised")
            else:
                diffs.append(f"{label}: desktop {desk_white_error} probe {phone_error}")
        else:
            neutral_hex, matrix_hex = parse_meta(phone_text)
            if le_hex(desk_white.as_shot_neutral, np.float64) != neutral_hex:
                check_neutral(diffs, f"{label} as_shot_neutral", desk_white.as_shot_neutral, neutral_hex)
            check_matrix(diffs, f"{label} color_matrix", desk_white.color_matrix, matrix_hex)

        for token in edges:
            edge = edge_value(token)
            op = op_for(token)
            try:
                desk = decode(photo, edge)
            except Exception as error:
                desk_error = f"{type(error).__name__}: {error}"
                desk = None
            else:
                desk_error = None
            px = None
            try:
                with tempfile.TemporaryDirectory(prefix="fpk-raw-") as folder:
                    px_path = Path(folder) / "camera.px"
                    phone_text = run_probe(
                        args.probe, ["edit-raw_decode", "decode", str(photo), token, str(px_path)]
                    )
                    px = read_px(px_path)
            except Exception as error:
                phone_error = str(error)
                phone_text = None
            else:
                phone_error = None
            name = f"{photo.name} decode {token}"
            if desk_error or phone_error:
                if desk_error and phone_error:
                    print(f"{name}: both raised")
                else:
                    diffs.append(f"{name}: desktop {desk_error} probe {phone_error}, op: {op}")
                continue
            neutral_hex, matrix_hex = parse_meta(phone_text)
            if le_hex(desk.as_shot_neutral, np.float64) != neutral_hex:
                check_neutral(diffs, f"{name} as_shot_neutral", desk.as_shot_neutral, neutral_hex)
            check_matrix(diffs, f"{name} color_matrix", desk.color_matrix, matrix_hex)
            check_camera(diffs, f"{name} camera_rgb", desk.camera_rgb, px, op)
    return print_total(diffs)


if __name__ == "__main__":
    raise SystemExit(main())
