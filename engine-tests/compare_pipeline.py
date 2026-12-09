"""Desktop camera_raw.pipeline.develop against fpk_probe edit-raw.

The picture is uint8 RGB. Identical pixels pass. A difference of 1 on fewer
than 0.1% of pixels is reported with the op and is not counted. A difference
of 2 or more fails. Temperatures and tints are Python floats (float64),
relative tolerance 1e-12. The profile name is exact text.

`none` on both sides is a match: that is what develop returns when the look
or the Adobe profile is missing, and when the file cannot be decoded.
"""

from __future__ import annotations

import sys
import tempfile
from pathlib import Path

import numpy as np
from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parent))

from edit_compare_common import (  # noqa: E402
    check_f64,
    check_pixels,
    float64_bits,
    make_parser,
    print_total,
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

# The 8-bit step is np.rint. The float step that can move a code by 1 is
# apply_baked's cv2.remap (INTER_LINEAR, BORDER_REPLICATE) on the sRGB grid.
PIXEL_OP = "apply_baked cv2.remap INTER_LINEAR / np.rint"


def raw_files(path: Path | None):
    if path is None:
        return
    path = Path(path)
    if path.is_file():
        if path.suffix.lower() in RAW_SUFFIXES:
            yield path
        return
    if not path.is_dir():
        return
    for child in sorted(path.iterdir()):
        if child.is_file() and child.suffix.lower() in RAW_SUFFIXES:
            yield child


def probe_float(value) -> str:
    if value is None:
        return "none"
    return "hex:" + float64_bits(value)


def parse_probe(text: str):
    lines = [line.strip() for line in text.splitlines() if line.strip()]
    if lines == ["none"]:
        return None
    if len(lines) != 3 or not lines[0].startswith("profile ") or not lines[1].startswith("as_shot "):
        raise RuntimeError("probe develop output:\n" + text)
    if not lines[2].startswith("used "):
        raise RuntimeError("probe develop output:\n" + text)
    name = bytes.fromhex(lines[0].split(" ", 1)[1]).decode("utf-8")
    shot = lines[1].split()
    used = lines[2].split()
    if len(shot) != 3 or len(used) != 3:
        raise RuntimeError("probe develop output:\n" + text)

    def f64(token: str) -> float:
        return struct_f64(token)

    return {
        "profile": name,
        "as_shot_temperature": f64(shot[1]),
        "as_shot_tint": f64(shot[2]),
        "temperature": f64(used[1]),
        "tint": f64(used[2]),
    }


def struct_f64(token: str) -> float:
    blob = bytes.fromhex(token)
    if len(blob) != 8:
        raise RuntimeError("float64 hex " + token)
    return float(np.frombuffer(blob, dtype="<f8")[0])


def one(diffs: list[str], develop, probe, label: str, path: Path, png: Path, look: str, max_edge, temperature, tint,
        explicit: bool) -> None:
    try:
        desk = develop(path, look=look, max_edge=max_edge, temperature=temperature, tint=tint)
    except Exception as exc:
        diffs.append(f"{label}: desktop raised {type(exc).__name__}: {exc}")
        return
    args = ["edit-raw", str(path), str(png)]
    if explicit:
        edge = "none" if max_edge is None else str(int(max_edge))
        args.extend([look, edge, probe_float(temperature), probe_float(tint)])
    try:
        text = run_probe(probe, args)
    except RuntimeError as exc:
        diffs.append(f"{label}: probe raised {exc}")
        return
    try:
        phone = parse_probe(text)
    except RuntimeError as exc:
        diffs.append(f"{label}: {exc}")
        return
    if desk is None and phone is None:
        return
    if desk is None or phone is None:
        diffs.append(f"{label}: desktop {'none' if desk is None else 'image'} vs probe {'none' if phone is None else 'image'}")
        return
    if desk.camera_profile != phone["profile"]:
        diffs.append(f"{label}: profile {desk.camera_profile!r} != {phone['profile']!r}")
    check_f64(diffs, f"{label} as_shot_temperature", desk.as_shot_temperature, phone["as_shot_temperature"])
    check_f64(diffs, f"{label} as_shot_tint", desk.as_shot_tint, phone["as_shot_tint"])
    check_f64(diffs, f"{label} temperature", desk.temperature, phone["temperature"])
    check_f64(diffs, f"{label} tint", desk.tint, phone["tint"])
    if desk.image.mode != "RGB":
        diffs.append(f"{label}: desktop mode {desk.image.mode}")
        return
    desk_px = np.asarray(desk.image)
    phone_px = np.asarray(Image.open(png).convert("RGB"))
    check_pixels(diffs, label, desk_px, phone_px, PIXEL_OP)


def main() -> int:
    parser = make_parser("Compare camera_raw.pipeline.develop to fpk_probe edit-raw.")
    args = parser.parse_args()
    missing = require_probe(args.probe)
    if missing is not None:
        return missing
    setup_desktop(args.desktop)
    from photoCulling.services.cullGrade.editing.camera_raw.pipeline import develop, forget_cache

    forget_cache()
    diffs: list[str] = []
    with tempfile.TemporaryDirectory(prefix="fpk-edit-raw-") as folder:
        root = Path(folder)
        absent = root / "missing.cr3"
        cases = [
            ("missing color", absent, "color", None, None, None, False),
            ("missing not-a-look", absent, "not-a-look", None, None, None, True),
            ("missing standard", absent, "standard", None, None, None, True),
        ]
        for photo in raw_files(args.photos):
            cases.append((f"{photo.name} color", photo, "color", None, None, None, False))
            cases.append((f"{photo.name} standard", photo, "standard", None, None, None, True))
            cases.append((f"{photo.name} standard 2048", photo, "standard", 2048, None, None, True))
            cases.append((f"{photo.name} standard 5200/10", photo, "standard", None, 5200.0, 10.0, True))
        for label, path, look, edge, temperature, tint, explicit in cases:
            png = root / (label.replace(" ", "_").replace("/", "_") + ".png")
            one(diffs, develop, args.probe, label, path, png, look, edge, temperature, tint, explicit)
    return print_total(diffs)


if __name__ == "__main__":
    sys.exit(main())
