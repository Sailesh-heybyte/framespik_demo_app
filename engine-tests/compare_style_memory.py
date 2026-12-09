"""Desktop style_memory.load / learn / summary against the edit-style_memory probe.

load and summary results are json.dumps text. A learned ``at`` is int(time.time()),
so that one integer may differ; it has to fall inside the clock window of the call.
Every other value, key order, int/float distinction, and the file text itself
(the phone file must already be json.dumps) is exact.
"""

from __future__ import annotations

import json
import math
import os
import tempfile
import time
from pathlib import Path

from edit_compare_common import make_parser, print_total, require_probe, run_probe, setup_desktop


def clone(value):
    if isinstance(value, dict):
        return {key: clone(item) for key, item in value.items()}
    if isinstance(value, list):
        return [clone(item) for item in value]
    return value


def write_json(path: Path, value) -> None:
    path.write_text(json.dumps(value), encoding="utf-8")


def pair(tmp: Path, name: str) -> tuple[Path, Path]:
    desk = tmp / f"{name}-desk"
    phone = tmp / f"{name}-phone"
    desk.mkdir()
    phone.mkdir()
    return desk, phone


def dumps_out(probe, args: list[str]) -> str:
    text = run_probe(probe, args)
    if text.endswith("\n"):
        text = text[:-1]
    return text


def same_text(diffs: list[str], name: str, desk: str, phone: str) -> None:
    if desk != phone:
        diffs.append(f"{name}: json text differs")


def check_fresh_at(diffs: list[str], name: str, store: dict, photo_ids: list[str], t0: float, t1: float) -> dict:
    lo = math.floor(min(t0, t1))
    hi = math.floor(max(t0, t1))
    out = clone(store)
    rows = out.get("rows")
    if not isinstance(rows, dict):
        diffs.append(f"{name}: rows missing")
        return out
    for photo_id in photo_ids:
        row = rows.get(photo_id)
        if not isinstance(row, dict) or "at" not in row:
            diffs.append(f"{name}: {photo_id} has no at")
            continue
        at = row["at"]
        if type(at) is not int or at < lo or at > hi:
            diffs.append(f"{name}: {photo_id} at {at!r} outside {lo}..{hi}")
        row["at"] = 0
    return out


def expect_learned(diffs: list[str], name: str, desk: Path, phone: Path, photo_ids: list[str], t0: float, t1: float) -> None:
    desk_path = desk / "edit-style.json"
    phone_path = phone / "edit-style.json"
    if not desk_path.is_file() or not phone_path.is_file():
        diffs.append(f"{name}: file missing desk={desk_path.is_file()} phone={phone_path.is_file()}")
        return
    desk_text = desk_path.read_text(encoding="utf-8")
    phone_text = phone_path.read_text(encoding="utf-8")
    if json.dumps(json.loads(desk_text)) != desk_text:
        diffs.append(f"{name}: desktop file is not json.dumps")
    if json.dumps(json.loads(phone_text)) != phone_text:
        diffs.append(f"{name}: phone file is not json.dumps")
    desk_store = check_fresh_at(diffs, name + " desk", json.loads(desk_text), photo_ids, t0, t1)
    phone_store = check_fresh_at(diffs, name + " phone", json.loads(phone_text), photo_ids, t0, t1)
    if json.dumps(desk_store) != json.dumps(phone_store):
        diffs.append(f"{name}: store differs")


def learn_files(tmp: Path, features: dict, gaps: dict) -> tuple[Path, Path]:
    learn_files.n += 1
    feat = tmp / f"features-{learn_files.n}.json"
    gap = tmp / f"gaps-{learn_files.n}.json"
    write_json(feat, features)
    write_json(gap, gaps)
    return feat, gap


learn_files.n = 0


def main() -> int:
    parser = make_parser("compare style_memory load, learn, and summary")
    args = parser.parse_args()
    missing = require_probe(args.probe)
    if missing is not None:
        return missing
    setup_desktop(args.desktop)
    from photoCulling.services.cullGrade.editing import style_memory

    diffs: list[str] = []
    probe = args.probe
    tmp = Path(tempfile.mkdtemp(prefix="style-memory-"))
    features = {"key": -3.0, "warm": -0.0, "chroma": 20.0, "spread": 0.5, "people": 1.0, "skinLight": 50.0}
    gaps = {"exposure": 1, "warmth": 1.5}

    same_text(diffs, "load none", json.dumps(style_memory.load(None)), dumps_out(probe, ["edit-style_memory", "load", "-"]))
    same_text(
        diffs, "summary none", json.dumps(style_memory.summary(None)), dumps_out(probe, ["edit-style_memory", "summary", "-"])
    )
    missing_root = tmp / "missing"
    same_text(
        diffs,
        "load missing",
        json.dumps(style_memory.load(missing_root)),
        dumps_out(probe, ["edit-style_memory", "load", str(missing_root)]),
    )
    same_text(
        diffs,
        "summary missing",
        json.dumps(style_memory.summary(missing_root)),
        dumps_out(probe, ["edit-style_memory", "summary", str(missing_root)]),
    )

    samples = {
        "object": {"rows": {"p": {"f": {"a": 1.0}, "light": "daylight", "r": {"exposure": 50.0}, "src": "app", "at": 10}}},
        "empty-rows": {"rows": {}},
        "unicode": {"note": "café", "mark": "😀", "rows": {}},
        "summary-shape": {
            "rows": {
                "a": {"src": "app"},
                "b": {"src": "xmp-empty", "light": "night"},
                "c": {"src": "xmp-failed", "light": "daylight"},
                "d": {"src": "app", "light": "daylight"},
                "e": {"src": "xmp", "light": "night"},
            }
        },
    }
    for name, store in samples.items():
        root = tmp / name
        root.mkdir()
        write_json(root / "edit-style.json", store)
        same_text(
            diffs,
            f"load {name}",
            json.dumps(style_memory.load(root)),
            dumps_out(probe, ["edit-style_memory", "load", str(root)]),
        )
        same_text(
            diffs,
            f"summary {name}",
            json.dumps(style_memory.summary(root)),
            dumps_out(probe, ["edit-style_memory", "summary", str(root)]),
        )

    raw_root = tmp / "raw"
    raw_root.mkdir()
    raw_text = '{"note": "keep", "rows": {"a": 1, "b": 2, "a": 3}, "tail": [true, false, null]}'
    (raw_root / "edit-style.json").write_text(raw_text, encoding="utf-8")
    same_text(
        diffs,
        "load duplicate keys",
        json.dumps(style_memory.load(raw_root)),
        dumps_out(probe, ["edit-style_memory", "load", str(raw_root)]),
    )

    for name, text in (("bad-json", "not-json"), ("array", "[1, 2]"), ("empty", "")):
        root = tmp / name
        root.mkdir()
        (root / "edit-style.json").write_text(text, encoding="utf-8")
        same_text(
            diffs,
            f"load {name}",
            json.dumps(style_memory.load(root)),
            dumps_out(probe, ["edit-style_memory", "load", str(root)]),
        )

    bad_row = tmp / "bad-row"
    bad_row.mkdir()
    write_json(bad_row / "edit-style.json", {"rows": {"a": 1}})
    desk_failed = False
    try:
        style_memory.summary(bad_row)
    except AttributeError:
        desk_failed = True
    phone_failed = False
    try:
        run_probe(probe, ["edit-style_memory", "summary", str(bad_row)])
    except RuntimeError:
        phone_failed = True
    if not (desk_failed and phone_failed):
        diffs.append(f"summary non-dict row: desktop_fail={desk_failed} probe_fail={phone_failed}")

    feat, gap = learn_files(tmp, features, gaps)
    absent = tmp / "absent-desk"
    absent_phone = tmp / "absent-phone"
    style_memory.learn(None, "photo", features, "daylight", gaps, "app")
    run_probe(probe, ["edit-style_memory", "learn", "-", "photo", str(feat), "daylight", str(gap), "app"])
    style_memory.learn(absent, "", features, "daylight", gaps, "app")
    run_probe(probe, ["edit-style_memory", "learn", str(absent_phone), "", str(feat), "daylight", str(gap), "app"])
    empty_gap = tmp / "empty-gaps.json"
    write_json(empty_gap, {})
    style_memory.learn(absent, "photo", features, "daylight", {}, "app")
    run_probe(
        probe, ["edit-style_memory", "learn", str(absent_phone), "photo", str(feat), "daylight", str(empty_gap), "app"]
    )
    if absent.exists() or absent_phone.exists():
        diffs.append("learn no-op created a file or directory")

    desk, phone = pair(tmp, "create")
    photo = "C:\\photos\\a.jpg"
    t0 = time.time()
    style_memory.learn(desk, photo, features, "daylight", gaps, "app")
    run_probe(probe, ["edit-style_memory", "learn", str(phone), photo, str(feat), "daylight", str(gap), "app"])
    t1 = time.time()
    expect_learned(diffs, "learn create", desk, phone, [photo], t0, t1)
    same_text(
        diffs,
        "summary after create",
        json.dumps(style_memory.summary(desk)),
        dumps_out(probe, ["edit-style_memory", "summary", str(phone)]),
    )

    desk, phone = pair(tmp, "batch")
    t0 = time.time()
    style_memory.learn(desk, "photo 1", features, "daylight", gaps, "app")
    desk_load = json.dumps(style_memory.load(desk))
    desk_sum = json.dumps(style_memory.summary(desk))
    phone_text = dumps_out(
        probe, ["edit-style_memory", "batch", str(phone), "photo 1", str(feat), "daylight", str(gap), "app"]
    )
    t1 = time.time()
    phone_lines = phone_text.split("\n")
    if len(phone_lines) != 2:
        diffs.append(f"batch lines {len(phone_lines)}")
    else:
        if json.dumps(json.loads(phone_lines[0])) != phone_lines[0]:
            diffs.append("batch load is not json.dumps")
        desk_zero = check_fresh_at(diffs, "batch desk", json.loads(desk_load), ["photo 1"], t0, t1)
        phone_zero = check_fresh_at(diffs, "batch phone", json.loads(phone_lines[0]), ["photo 1"], t0, t1)
        if json.dumps(desk_zero) != json.dumps(phone_zero):
            diffs.append("batch load differs")
        same_text(diffs, "batch summary", desk_sum, phone_lines[1])

    desk, phone = pair(tmp, "replace")
    t0 = time.time()
    style_memory.learn(desk, "photo-0", features, "daylight", gaps, "app")
    run_probe(probe, ["edit-style_memory", "learn", str(phone), "photo-0", str(feat), "daylight", str(gap), "app"])
    style_memory.learn(desk, "photo-1", features, "warm", gaps, "app")
    run_probe(probe, ["edit-style_memory", "learn", str(phone), "photo-1", str(feat), "warm", str(gap), "app"])
    second_features = {"key": 1.0}
    second_gaps = {"exposure": 2.0}
    feat2, gap2 = learn_files(tmp, second_features, second_gaps)
    style_memory.learn(desk, "photo-0", second_features, "night", second_gaps, "xmp")
    run_probe(probe, ["edit-style_memory", "learn", str(phone), "photo-0", str(feat2), "night", str(gap2), "xmp"])
    t1 = time.time()
    expect_learned(diffs, "learn replace", desk, phone, ["photo-0", "photo-1"], t0, t1)

    desk, phone = pair(tmp, "keep")
    initial = {"rows": None, "keep": 1}
    write_json(desk / "edit-style.json", initial)
    write_json(phone / "edit-style.json", initial)
    t0 = time.time()
    style_memory.learn(desk, "q", {}, "", {"exposure": 2.0}, "app")
    empty_feat = tmp / "empty-features.json"
    write_json(empty_feat, {})
    exposure = tmp / "exposure.json"
    write_json(exposure, {"exposure": 2.0})
    run_probe(probe, ["edit-style_memory", "learn", str(phone), "q", str(empty_feat), "", str(exposure), "app"])
    t1 = time.time()
    expect_learned(diffs, "learn null rows", desk, phone, ["q"], t0, t1)

    desk, phone = pair(tmp, "trim")
    rows = {}
    for index in range(4000):
        rows[f"p{index:04d}"] = {
            "f": {},
            "light": "daylight",
            "r": {"exposure": 1.0},
            "src": "app",
            "at": 0 if index < 2 else index,
        }
    seeded = {"rows": rows}
    write_json(desk / "edit-style.json", seeded)
    write_json(phone / "edit-style.json", seeded)
    t0 = time.time()
    style_memory.learn(desk, "fresh", {"people": 0.0}, "night", {"tint": -2.0}, "app")
    fresh_f, fresh_g = learn_files(tmp, {"people": 0.0}, {"tint": -2.0})
    run_probe(probe, ["edit-style_memory", "learn", str(phone), "fresh", str(fresh_f), "night", str(fresh_g), "app"])
    t1 = time.time()
    expect_learned(diffs, "learn trim", desk, phone, ["fresh"], t0, t1)

    desk, phone = pair(tmp, "cache")
    before = {"rows": {"a": {"src": "app", "light": "daylight"}}}
    after = {"rows": {"b": {"src": "app", "light": "night"}}}
    before_path = tmp / "cache-before.json"
    after_path = tmp / "cache-after.json"
    write_json(before_path, before)
    write_json(after_path, after)
    dest = desk / "edit-style.json"
    dest.write_bytes(before_path.read_bytes())
    first = json.dumps(style_memory.load(desk))
    stamp = dest.stat().st_mtime_ns
    dest.write_bytes(after_path.read_bytes())
    os.utime(dest, ns=(stamp, stamp))
    second = json.dumps(style_memory.load(desk))
    phone_text = dumps_out(probe, ["edit-style_memory", "cache", str(phone), str(before_path), str(after_path)])
    phone_lines = phone_text.split("\n")
    if len(phone_lines) != 2:
        diffs.append(f"cache lines {len(phone_lines)}")
    else:
        same_text(diffs, "cache first", first, phone_lines[0])
        same_text(diffs, "cache second", second, phone_lines[1])

    return print_total(diffs)


if __name__ == "__main__":
    raise SystemExit(main())
