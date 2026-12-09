"""Compare an adb pull of editSelfTest with the golden_edit.py folder.

Both directories contain manifest.json (kind "edit-self-test") and, once the
self-test has rendered, one panel JSON, one XMP sidecar, and one PNG per case.

    adb pull <editSelfTest outDir> <phone-dir>
    python engine-tests/compare_device.py --phone <phone-dir> --golden <golden-dir>

A case may point at its files with "panel", "xmp", and "png". Each value is a
path relative to that directory, or an absolute path from the machine that
wrote the manifest. Absolute paths are resolved again under the pulled
directory, so a phone path still finds the file after adb pull. When a key is
omitted, the file is <case id>.panel.json, <case id>.xmp, or <case id>.png
next to the manifest.

Panel JSON is compared as values. Float64 numbers use a relative tolerance of
1e-12. XMP is compared as raw bytes. PNG is read with Pillow (L, RGB, or RGBA,
the same channels writePng stores) and judged with the uint8 pixel rule: a
maximum difference of 0, or 1 on strictly fewer than 0.1% of samples. A
difference of 2 or more fails.

While either side still has ran other than true, or neither side has a panel,
XMP, or PNG on disk, the result is TOTAL differences: NOT RUN.
"""

from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

try:
    import numpy as np
    from PIL import Image
    from edit_compare_common import check_f64, check_pixels
except ImportError as error:
    print("max pixel diff: NOT RUN")
    print("percent pixels differing: NOT RUN")
    print(f"op: {error}")
    print("TOTAL differences: NOT RUN")
    raise SystemExit(2)

PANEL_OP = "panel json"
XMP_OP = "sidecarText"
PNG_OP = "editSelfTest png"
CASE_OP = "case list"
PNG_MODES = ("L", "RGB", "RGBA")
META_KEYS = ("kind", "event", "preset", "strength")


class PixelStats:
    def __init__(self) -> None:
        self.compared = 0
        self.max_diff = 0
        self.worst_percent = 0.0
        self.worst_name = ""

    def observe(self, max_diff: int, fraction: float, name: str) -> None:
        self.compared += 1
        percent = fraction * 100.0
        if self.compared == 1 or max_diff > self.max_diff or (
            max_diff == self.max_diff and percent > self.worst_percent
        ):
            self.max_diff = max_diff
            self.worst_percent = percent
            self.worst_name = name


def not_run(reason: str) -> None:
    print("max pixel diff: NOT RUN")
    print("percent pixels differing: NOT RUN")
    print(f"op: {reason}")
    print("TOTAL differences: NOT RUN")
    raise SystemExit(2)


def is_file(path: Path) -> bool:
    try:
        return path.is_file()
    except OSError:
        return False


def load_manifest(folder: Path, label: str) -> dict:
    path = folder / "manifest.json"
    if not is_file(path):
        not_run(f"{label} manifest is missing")
    try:
        body = json.loads(path.read_text(encoding="utf-8-sig"))
    except (OSError, UnicodeError, json.JSONDecodeError) as error:
        not_run(f"{label} manifest is not json ({error})")
    if not isinstance(body, dict):
        not_run(f"{label} manifest is not an object")
    kind = body.get("kind")
    if kind is not None and kind != "edit-self-test":
        not_run(f"{label} manifest kind is {kind!r}")
    return body


def rooted(path: Path) -> bool:
    """Absolute, or a drive-less root such as ``/sdcard/...`` on Windows."""
    return path.is_absolute() or bool(path.anchor)


def locate(folder: Path, recorded: str, case_id: str) -> Path:
    """Find a manifest path inside the pulled directory.

    A relative path is used as written. An absolute path that still exists
    (the golden folder on the machine that wrote it) is used directly. A phone
    path such as ``/sdcard/.../name`` is not a file on the PC after ``adb pull``,
    so each tail of that path is tried under ``folder``.
    """
    raw = Path(recorded)
    if not rooted(raw):
        return folder / raw
    if is_file(raw):
        return raw
    body = raw.parts[1:] if raw.parts[:1] == (raw.anchor,) else raw.parts
    found: list[Path] = []
    for start in range(len(body)):
        candidate = folder.joinpath(*body[start:])
        if is_file(candidate):
            found.append(candidate)
    for candidate in found:
        if case_id and case_id in str(candidate):
            return candidate
    # A shared name such as panel.json must not satisfy every case.
    fallback = folder / raw.name
    if is_file(fallback) and case_id and case_id not in fallback.name:
        return folder / "__unresolved__" / case_id / raw.name
    return fallback


def case_path(folder: Path, case: dict, key: str, suffix: str) -> Path:
    case_id = case.get("id")
    recorded = case.get(key)
    if isinstance(recorded, str) and recorded.strip():
        return locate(folder, recorded.strip(), case_id if isinstance(case_id, str) else "")
    if isinstance(case_id, str) and case_id not in (".", "..") and Path(case_id).name == case_id:
        return folder / f"{case_id}{suffix}"
    return folder / f"missing-id{suffix}"


def any_artifact(folder: Path, cases: list) -> bool:
    for case in cases:
        if not isinstance(case, dict):
            continue
        for key, suffix in (("panel", ".panel.json"), ("xmp", ".xmp"), ("png", ".png")):
            if is_file(case_path(folder, case, key, suffix)):
                return True
    return False


def index_cases(rows: list, label: str, diffs: list[str]) -> tuple[dict, list[str]]:
    found: dict = {}
    order: list[str] = []
    for row in rows:
        if not isinstance(row, dict):
            diffs.append(f"{label}: case is not an object, op: {CASE_OP}")
            continue
        case_id = row.get("id")
        if not isinstance(case_id, str) or case_id == "":
            diffs.append(f"{label}: case missing id, op: {CASE_OP}")
            continue
        if case_id in found:
            diffs.append(f"{case_id}: duplicate id on {label}, op: {CASE_OP}")
            continue
        found[case_id] = row
        order.append(case_id)
    return found, order


def file_name(value) -> str | None:
    if not isinstance(value, str) or value.strip() == "":
        return None
    return Path(value).name


def read_json(path: Path):
    try:
        text = path.read_bytes().decode("utf-8-sig")
    except (OSError, UnicodeError) as error:
        raise ValueError(str(error)) from error
    try:
        return json.loads(text)
    except json.JSONDecodeError as error:
        raise ValueError(f"not json ({error})") from error


def check_f64_op(diffs: list[str], name: str, golden, phone, op: str) -> None:
    before = len(diffs)
    check_f64(diffs, name, golden, phone)
    for index in range(before, len(diffs)):
        diffs[index] = f"{diffs[index]}, op: {op}"


def compare_json(diffs: list[str], name: str, golden, phone, op: str) -> None:
    if isinstance(golden, bool) or isinstance(phone, bool):
        if golden is not phone:
            diffs.append(f"{name}: phone {phone!r} golden {golden!r}, op: {op}")
        return
    if golden is None or phone is None:
        if golden is not phone:
            diffs.append(f"{name}: phone {phone!r} golden {golden!r}, op: {op}")
        return
    if isinstance(golden, (int, float)) and isinstance(phone, (int, float)):
        check_f64_op(diffs, name, golden, phone, op)
        return
    if isinstance(golden, str) and isinstance(phone, str):
        if golden != phone:
            diffs.append(f"{name}: strings differ, op: {op}")
        return
    if isinstance(golden, list) and isinstance(phone, list):
        if len(golden) != len(phone):
            diffs.append(f"{name}: length phone {len(phone)} golden {len(golden)}, op: {op}")
            return
        if golden and all(_number(item) for item in golden) and all(_number(item) for item in phone):
            check_f64_op(diffs, name, golden, phone, op)
            return
        for index, (left, right) in enumerate(zip(golden, phone)):
            compare_json(diffs, f"{name}[{index}]", left, right, op)
        return
    if isinstance(golden, dict) and isinstance(phone, dict):
        for key in sorted(set(golden) - set(phone)):
            diffs.append(f"{name}.{key}: missing on phone, op: {op}")
        for key in sorted(set(phone) - set(golden)):
            diffs.append(f"{name}.{key}: missing on golden, op: {op}")
        for key in sorted(set(golden) & set(phone)):
            compare_json(diffs, f"{name}.{key}", golden[key], phone[key], op)
        return
    diffs.append(f"{name}: phone {type(phone).__name__} golden {type(golden).__name__}, op: {op}")


def _number(value) -> bool:
    return isinstance(value, (int, float)) and not isinstance(value, bool)


def byte_offset(golden: bytes, phone: bytes) -> int:
    size = min(len(golden), len(phone))
    for index in range(size):
        if golden[index] != phone[index]:
            return index
    return size


def load_png(path: Path) -> np.ndarray:
    with Image.open(path) as image:
        if image.mode not in PNG_MODES:
            raise ValueError(f"mode {image.mode}")
        array = np.array(image)
    if array.dtype != np.uint8:
        raise ValueError(f"dtype {array.dtype}")
    return array


def observe_pixels(stats: PixelStats, golden: np.ndarray, phone: np.ndarray, name: str) -> None:
    if golden.shape != phone.shape or golden.dtype != np.uint8 or phone.dtype != np.uint8 or golden.size == 0:
        return
    delta = np.abs(golden.astype(np.int16) - phone.astype(np.int16))
    max_diff = int(delta.max())
    fraction = int(np.count_nonzero(delta)) / golden.size
    stats.observe(max_diff, fraction, name)


def compare_panel(diffs: list[str], case_id: str, phone_path: Path, golden_path: Path) -> None:
    try:
        golden_panel = read_json(golden_path)
        phone_panel = read_json(phone_path)
    except ValueError as error:
        diffs.append(f"{case_id} panel: {error}, op: {PANEL_OP}")
        return
    compare_json(diffs, f"{case_id} panel", golden_panel, phone_panel, PANEL_OP)


def compare_xmp(diffs: list[str], case_id: str, phone_path: Path, golden_path: Path) -> None:
    try:
        golden_bytes = golden_path.read_bytes()
        phone_bytes = phone_path.read_bytes()
    except OSError as error:
        diffs.append(f"{case_id} xmp: {error}, op: {XMP_OP}")
        return
    if phone_bytes != golden_bytes:
        offset = byte_offset(golden_bytes, phone_bytes)
        diffs.append(
            f"{case_id} xmp: bytes differ at {offset} "
            f"(phone {len(phone_bytes)} golden {len(golden_bytes)}), op: {XMP_OP}"
        )


def compare_png(diffs: list[str], stats: PixelStats, case_id: str, phone_path: Path, golden_path: Path) -> None:
    for label, path in (("phone", phone_path), ("golden", golden_path)):
        if path.suffix.lower() != ".png":
            diffs.append(f"{case_id}: {label} render suffix {path.suffix or '(none)'}, op: {PNG_OP}")
            return
    try:
        golden_image = load_png(golden_path)
    except (OSError, ValueError) as error:
        diffs.append(f"{case_id} png: golden {error}, op: {PNG_OP}")
        golden_image = None
    try:
        phone_image = load_png(phone_path)
    except (OSError, ValueError) as error:
        diffs.append(f"{case_id} png: phone {error}, op: {PNG_OP}")
        phone_image = None
    if golden_image is None or phone_image is None:
        return
    observe_pixels(stats, golden_image, phone_image, case_id)
    check_pixels(diffs, f"{case_id} png", golden_image, phone_image, PNG_OP)


def compare_case(diffs: list[str], stats: PixelStats, case_id: str, phone_dir: Path, phone_case: dict,
                 golden_dir: Path, golden_case: dict) -> None:
    phone_photo = file_name(phone_case.get("photo"))
    golden_photo = file_name(golden_case.get("photo"))
    if phone_photo != golden_photo:
        diffs.append(f"{case_id} photo: phone {phone_photo!r} golden {golden_photo!r}, op: {CASE_OP}")
    for key in META_KEYS:
        if phone_case.get(key) != golden_case.get(key):
            diffs.append(
                f"{case_id} {key}: phone {phone_case.get(key)!r} golden {golden_case.get(key)!r}, op: {CASE_OP}"
            )
    if "status" in phone_case and "status" in golden_case and phone_case["status"] != golden_case["status"]:
        diffs.append(
            f"{case_id} status: phone {phone_case['status']!r} golden {golden_case['status']!r}, op: {CASE_OP}"
        )
    pairs = (
        ("panel", ".panel.json", compare_panel),
        ("xmp", ".xmp", compare_xmp),
    )
    for key, suffix, compare in pairs:
        phone_path = case_path(phone_dir, phone_case, key, suffix)
        golden_path = case_path(golden_dir, golden_case, key, suffix)
        if not is_file(phone_path) or not is_file(golden_path):
            if not is_file(phone_path):
                diffs.append(f"{case_id}: phone {key} missing ({phone_path}), op: {PANEL_OP if key == 'panel' else XMP_OP}")
            if not is_file(golden_path):
                diffs.append(f"{case_id}: golden {key} missing ({golden_path}), op: {PANEL_OP if key == 'panel' else XMP_OP}")
            continue
        compare(diffs, case_id, phone_path, golden_path)
    phone_png = case_path(phone_dir, phone_case, "png", ".png")
    golden_png = case_path(golden_dir, golden_case, "png", ".png")
    if not is_file(phone_png) or not is_file(golden_png):
        if not is_file(phone_png):
            diffs.append(f"{case_id}: phone png missing ({phone_png}), op: {PNG_OP}")
        if not is_file(golden_png):
            diffs.append(f"{case_id}: golden png missing ({golden_png}), op: {PNG_OP}")
        return
    compare_png(diffs, stats, case_id, phone_png, golden_png)


def print_result(diffs: list[str], stats: PixelStats) -> int:
    for row in diffs:
        print(row)
    if stats.compared == 0:
        print("max pixel diff: none compared")
        print("percent pixels differing: none compared")
        print(f"op: {PNG_OP}")
    else:
        print(f"max pixel diff: {stats.max_diff}")
        print(f"percent pixels differing: {stats.worst_percent:.6f}")
        if stats.max_diff == 0:
            print(f"op: {PNG_OP}")
        else:
            print(f"op: {PNG_OP} {stats.worst_name}")
    print(f"TOTAL differences: {len(diffs)}")
    return 1 if diffs else 0


def main() -> int:
    parser = argparse.ArgumentParser(description="Compare an editSelfTest adb pull with golden_edit.py")
    parser.add_argument("--phone", required=True, type=Path)
    parser.add_argument("--golden", required=True, type=Path)
    args = parser.parse_args()
    phone_dir = args.phone
    golden_dir = args.golden
    phone = load_manifest(phone_dir, "phone")
    golden = load_manifest(golden_dir, "golden")
    if phone.get("ran") is not True or golden.get("ran") is not True:
        not_run("self-test skeleton wrote no panels, XMP, or pixels")
    phone_cases = phone.get("cases")
    golden_cases = golden.get("cases")
    if not isinstance(phone_cases, list) or not phone_cases or not isinstance(golden_cases, list) or not golden_cases:
        not_run("a case list is empty")
    if not any_artifact(phone_dir, phone_cases) or not any_artifact(golden_dir, golden_cases):
        not_run("no panel, XMP, or pixels were written")
    diffs: list[str] = []
    if phone.get("photos") != golden.get("photos"):
        diffs.append(f"photos: phone {phone.get('photos')!r} golden {golden.get('photos')!r}, op: {CASE_OP}")
    phone_found, phone_order = index_cases(phone_cases, "phone", diffs)
    golden_found, golden_order = index_cases(golden_cases, "golden", diffs)
    if phone_order != golden_order:
        phone_ids = set(phone_order)
        golden_ids = set(golden_order)
        if phone_ids == golden_ids:
            diffs.append(f"case list order differs ({len(phone_order)} ids), op: {CASE_OP}")
        else:
            for case_id in golden_order:
                if case_id not in phone_ids:
                    diffs.append(f"{case_id}: missing on phone, op: {CASE_OP}")
            for case_id in phone_order:
                if case_id not in golden_ids:
                    diffs.append(f"{case_id}: missing on golden, op: {CASE_OP}")
    stats = PixelStats()
    for case_id in golden_order:
        if case_id not in phone_found:
            continue
        compare_case(diffs, stats, case_id, phone_dir, phone_found[case_id], golden_dir, golden_found[case_id])
    return print_result(diffs, stats)


if __name__ == "__main__":
    raise SystemExit(main())
