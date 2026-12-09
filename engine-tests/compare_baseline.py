"""Desktop camera_raw.baseline versus fpk_probe edit-baseline.

Floats are Python floats (float64), so a relative tolerance of 1e-12 applies.
The store file is bytes, so those must match exactly, including Windows newlines.
"""

from __future__ import annotations

import json
import os
import struct
import sys
import tempfile
import threading
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

from edit_compare_common import (  # noqa: E402
    check_f64,
    iter_photos,
    make_parser,
    print_total,
    require_probe,
    run_probe,
    setup_desktop,
)


def tiff_bytes(endian: str, entries: list[tuple[int, int, int, bytes]], payload_at: int | None = None) -> bytes:
    """A one-IFD TIFF. payload_at forces the first out-of-line payload to that offset."""
    count = struct.pack(endian + "H", len(entries))
    table_size = 2 + len(entries) * 12 + 4
    rows = b""
    heap = bytearray()
    for tag, kind, items, payload in entries:
        if len(payload) <= 4 and payload_at is None:
            rows += struct.pack(endian + "HHI", tag, kind, items) + payload.ljust(4, b"\0")
        else:
            offset = payload_at if payload_at is not None and not heap else 8 + table_size + len(heap)
            rows += struct.pack(endian + "HHII", tag, kind, items, offset)
            if payload_at is not None and len(heap) == 0:
                pad = offset - (8 + table_size)
                if pad < 0:
                    raise ValueError("payload offset overlaps the IFD")
                heap += b"\0" * pad
            heap += payload
    header = (b"II" if endian == "<" else b"MM") + struct.pack(endian + "H", 42) + struct.pack(endian + "I", 8)
    return header + count + rows + struct.pack(endian + "I", 0) + bytes(heap)


def camera_arg(camera: str) -> str:
    try:
        camera.encode("ascii")
    except UnicodeEncodeError:
        return "hex:" + camera.encode("utf-8").hex()
    return camera


def probe_text(probe, args: list[str]) -> str:
    try:
        return run_probe(probe, args).strip()
    except RuntimeError as err:
        return f"ERROR {err}"


def as_float(text: str):
    if text == "none":
        return None
    if text.startswith("ERROR") or len(text) != 16:
        return text
    return struct.unpack("<d", bytes.fromhex(text))[0]


def check_optional(diffs: list[str], name: str, desk, phone_text: str) -> None:
    phone = as_float(phone_text)
    if isinstance(phone, str):
        diffs.append(f"{name}: probe {phone}")
        return
    if desk is None and phone is None:
        return
    if desk is None or phone is None:
        diffs.append(f"{name}: desktop {desk!r} probe {phone!r}")
        return
    check_f64(diffs, name, desk, phone)


def store_bytes(path: Path):
    if not path.is_file():
        return None
    return path.read_bytes()


def write_store(path: Path, payload) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    if isinstance(payload, str):
        path.write_text(payload, encoding="utf-8")
    else:
        path.write_text(json.dumps(payload, indent=1), encoding="utf-8")


def join_warm() -> None:
    for thread in threading.enumerate():
        if thread.name == "raw-baseline-warm" and thread is not threading.current_thread():
            thread.join(timeout=120)


def main() -> int:
    parser = make_parser("camera_raw.baseline against edit-baseline")
    args = parser.parse_args()
    missing = require_probe(args.probe)
    if missing is not None:
        return missing
    setup_desktop(args.desktop)
    from photoCulling.services.cullGrade.editing.camera_raw import baseline
    from photoCulling.services.cullGrade.imaging.exif_read import read_exif

    work = Path(tempfile.mkdtemp(prefix="fpk_baseline_"))
    os.environ["FRAMESPIK_WORKSPACE_DATA_DIR"] = str(work)
    store = work / "camera-raw" / "baseline-exposure.json"
    diffs: list[str] = []

    def reset() -> None:
        baseline._known = None

    folder = work / "files"
    folder.mkdir()
    cases = {
        "neg": tiff_bytes("<", [(50730, 10, 1, struct.pack("<ii", -1, 4))]),
        "zero": tiff_bytes("<", [(50730, 10, 1, struct.pack("<ii", 0, 1))]),
        "half": tiff_bytes("<", [(50730, 10, 1, struct.pack("<ii", 1, 2))]),
        "f32": tiff_bytes("<", [(50730, 11, 1, struct.pack("<f", 0.35))]),
        "be": tiff_bytes(">", [(50730, 10, 1, struct.pack(">ii", 1, 2))]),
        "div0": tiff_bytes("<", [(50730, 10, 1, struct.pack("<ii", 5, 0))]),
        "short": tiff_bytes("<", [(50730, 3, 1, struct.pack("<H", 7))]),
        "missing-tag": tiff_bytes("<", [(256, 3, 1, struct.pack("<H", 1))]),
        "far": tiff_bytes("<", [(50730, 10, 1, struct.pack("<ii", 1, 4))], payload_at=4 * 1024 * 1024),
        "garbage": b"nope",
        "empty": b"",
    }
    paths = {}
    for name, data in cases.items():
        path = folder / f"{name}.dng"
        path.write_bytes(data)
        paths[name] = path

    for name, path in paths.items():
        desk = baseline.dng_baseline(path)
        phone = probe_text(args.probe, ["edit-baseline", "dng", str(path)])
        check_optional(diffs, f"dng {name}", desk, phone)
        reset()
        desk_exp = baseline.baseline_exposure(path, "ignored")
        phone_exp = probe_text(args.probe, ["edit-baseline", "exposure", str(path), "ignored"])
        check_optional(diffs, f"exposure dng {name}", desk_exp, phone_exp)

    missing_file = folder / "absent.dng"
    check_optional(
        diffs,
        "dng absent",
        baseline.dng_baseline(missing_file),
        probe_text(args.probe, ["edit-baseline", "dng", str(missing_file)]),
    )

    desk_conv = baseline.converter_path()
    phone_conv = probe_text(args.probe, ["edit-baseline", "converter"])
    desk_conv_text = str(desk_conv) if desk_conv is not None else "none"
    if desk_conv_text != phone_conv:
        diffs.append(f"converter: {desk_conv_text!r} != {phone_conv!r}")

    def run_exposure(label: str, path: Path, camera: str) -> None:
        reset()
        desk = baseline.baseline_exposure(path, camera)
        phone = probe_text(args.probe, ["edit-baseline", "exposure", str(path), camera_arg(camera)])
        check_optional(diffs, label, desk, phone)

    cr3 = folder / "x.CR3"
    cr3.write_bytes(b"not a raw")
    write_store(store, {"version": 1, "cameras": {"ILCE-7M4": -0.35, "unknown": 0.2, "é": 0.25}})
    seeded = store_bytes(store)
    run_exposure("cache strip", cr3, "  ILCE-7M4  ")
    run_exposure("cache blank", cr3, "   ")
    run_exposure("cache unicode", cr3, "é")
    if store_bytes(store) != seeded:
        diffs.append("cache hit rewrote baseline-exposure.json")

    write_store(store, {"version": True, "cameras": {"A": True, "B": False}})
    run_exposure("bool version", cr3, "A")
    run_exposure("bool false value", cr3, "B")

    write_store(store, json.dumps({"version": 1, "cameras": {"A": "0.5"}}))
    run_exposure("string float", cr3, "A")

    # A bad cameras value drops the whole dict. The next remember must not keep A.
    write_store(store, json.dumps({"version": 1, "cameras": {"A": 0.5, "B": "nope"}}))
    reset()
    baseline._remember("C", 0.25)
    bad_desk = store_bytes(store)
    write_store(store, json.dumps({"version": 1, "cameras": {"A": 0.5, "B": "nope"}}))
    phone_text = probe_text(args.probe, ["edit-baseline", "remember", "C", "0.25"])
    if phone_text != "ok":
        diffs.append(f"remember bad-load: probe {phone_text}")
    if store_bytes(store) != bad_desk:
        diffs.append("remember after a bad cameras value: store bytes differ")

    write_store(store, {"version": 2, "cameras": {"Z": 1.5}})
    reset()
    baseline._remember("A", 0.5)
    version_desk = store_bytes(store)
    write_store(store, {"version": 2, "cameras": {"Z": 1.5}})
    phone_text = probe_text(args.probe, ["edit-baseline", "remember", "A", "0.5"])
    if phone_text != "ok":
        diffs.append(f"remember version: probe {phone_text}")
    if store_bytes(store) != version_desk:
        diffs.append("remember after version 2: store bytes differ")

    if store.is_file():
        store.unlink()
    reset()
    baseline._remember("A", 0.25)
    baseline._remember("B", 0.5)
    baseline._remember("A", 0.75)
    baseline._remember("C", -1.0)
    baseline._remember('A"B', 0.5)
    baseline._remember("a\\b", -1.0)
    baseline._remember("é", 0.25)
    fresh_desk = store_bytes(store)
    if store.is_file():
        store.unlink()
    phone_text = probe_text(
        args.probe,
        [
            "edit-baseline",
            "remember",
            "A",
            "0.25",
            "B",
            "0.5",
            "A",
            "0.75",
            "C",
            "-1.0",
            'A"B',
            "0.5",
            "a\\b",
            "-1.0",
            "hex:c3a9",
            "0.25",
        ],
    )
    if phone_text != "ok":
        diffs.append(f"remember sequence: probe {phone_text}")
    if store_bytes(store) != fresh_desk:
        diffs.append("remember sequence: store bytes differ")

    write_store(store, {"version": 1, "cameras": {"unknown": 0.2}})
    seeded = store_bytes(store)
    jpg = folder / "a.jpg"
    jpg.write_bytes(b"\xff\xd8\xff\xd9")
    dng = paths["half"]
    nef = folder / "d.nef"
    nef.write_bytes(b"x")
    warm_paths = [jpg, dng, cr3, nef, folder / "missing.cr3"]
    reset()
    baseline.warm(warm_paths)
    warm_desk = store_bytes(store)
    write_store(store, {"version": 1, "cameras": {"unknown": 0.2}})
    phone_text = probe_text(args.probe, ["edit-baseline", "warm", *[str(path) for path in warm_paths]])
    if phone_text != "ok":
        diffs.append(f"warm: probe {phone_text}")
    if store_bytes(store) != warm_desk:
        diffs.append("warm: store bytes differ")
    if warm_desk != seeded:
        diffs.append("warm changed a cache-hit store")

    write_store(store, {"version": 1, "cameras": {"unknown": 0.125}})
    seeded = store_bytes(store)
    reset()
    baseline._known = {"unknown": 0.125}
    baseline.warm_in_background([dng, jpg, cr3])
    join_warm()
    bg_desk = store_bytes(store)
    write_store(store, {"version": 1, "cameras": {"unknown": 0.125}})
    phone_text = probe_text(args.probe, ["edit-baseline", "warm-bg", str(dng), str(jpg), str(cr3)])
    if phone_text != "ok":
        diffs.append(f"warm-bg: probe {phone_text}")
    if store_bytes(store) != bg_desk:
        diffs.append("warm-bg: store bytes differ")

    # Only DNG paths: the desktop starts no thread.
    reset()
    baseline.warm_in_background([dng])
    join_warm()
    phone_text = probe_text(args.probe, ["edit-baseline", "warm-bg", str(dng)])
    if phone_text != "ok":
        diffs.append(f"warm-bg dng: probe {phone_text}")

    if baseline.converter_path() is None:
        reset()
        if store.is_file():
            store.unlink()
        desk_miss = baseline.baseline_exposure(cr3, "No Such Camera")
        if store.is_file():
            store.unlink()
        phone_miss = probe_text(args.probe, ["edit-baseline", "exposure", str(cr3), "No Such Camera"])
        check_optional(diffs, "cache miss without converter", desk_miss, phone_miss)
        if store.is_file():
            diffs.append("cache miss wrote a store when the converter is absent")
    else:
        print(f"converter present ({baseline.converter_path()}); cache-miss convert was not run")

    if args.photos:
        for photo in iter_photos(args.photos):
            reset()
            desk = baseline.dng_baseline(photo) if photo.suffix.lower() == ".dng" else None
            if photo.suffix.lower() == ".dng":
                phone = probe_text(args.probe, ["edit-baseline", "dng", str(photo)])
                check_optional(diffs, f"photo dng {photo.name}", desk, phone)
            camera = read_exif(photo).get("camera") or ""
            reset()
            desk_exp = baseline.baseline_exposure(photo, camera)
            phone_exp = probe_text(args.probe, ["edit-baseline", "exposure", str(photo), camera_arg(camera)])
            check_optional(diffs, f"photo exposure {photo.name}", desk_exp, phone_exp)

    return print_total(diffs)


if __name__ == "__main__":
    sys.exit(main())
