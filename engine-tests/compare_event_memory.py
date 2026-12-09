"""Desktop event_memory.record against the edit-event_memory probe.

The result is the bytes of auto-event.json (json.dumps, no trailing newline).
A missing file matches a missing file. auto-event.tmp must not be left behind.

Write cases need pyjson dumps (FPK_HAS_PY_DUMPS). Until that symbol is linked,
record raises NOT-PORTED after mkdir and the probe exit is a difference.
"""

from __future__ import annotations

import json
import shutil
import tempfile
from pathlib import Path

from edit_compare_common import make_parser, print_total, require_probe, run_probe, setup_desktop


def _mismatch(desk: bytes | None, phone: bytes | None) -> str:
    if desk is None or phone is None:
        return f"present {desk is not None} vs {phone is not None}"
    limit = min(len(desk), len(phone))
    at = next((i for i in range(limit) if desk[i] != phone[i]), limit)
    return f"at byte {at}, len {len(desk)} vs {len(phone)}"


def run_case(diffs, probe, mod, name, *, photo="a.jpg", row=None, row_text=None, initial=None,
             initial_bytes=None, none=False, empty_name=False, nested=False, folder_file=False):
    parent = Path(tempfile.mkdtemp(prefix="fpk-em-"))
    try:
        desk = parent / "desk"
        phone = parent / "phone"
        if folder_file:
            desk.write_bytes(b"x")
            phone.write_bytes(b"x")
            desk_dir, phone_dir = desk, phone
        elif nested:
            desk_dir, phone_dir = desk / "a" / "b", phone / "a" / "b"
        else:
            desk.mkdir()
            phone.mkdir()
            desk_dir, phone_dir = desk, phone
        if initial is not None or initial_bytes is not None:
            desk_dir.mkdir(parents=True, exist_ok=True)
            phone_dir.mkdir(parents=True, exist_ok=True)
            payload = initial_bytes if initial_bytes is not None else json.dumps(initial).encode("utf-8")
            (desk_dir / mod.FILE_NAME).write_bytes(payload)
            (phone_dir / mod.FILE_NAME).write_bytes(payload)
        if row_text is None:
            row_text = json.dumps({} if row is None else row)
        row_obj = json.loads(row_text)
        row_path = parent / "row.json"
        row_path.write_bytes(row_text.encode("utf-8"))
        photo_name = "" if empty_name else photo
        try:
            mod.record(None if none else desk_dir, photo_name, row_obj)
        except Exception as exc:
            diffs.append(f"{name}: desktop {type(exc).__name__}: {exc}, op: json.dumps")
            return
        try:
            run_probe(probe, [
                "edit-event_memory", "record",
                "-" if none else str(phone_dir), photo_name, str(row_path),
            ])
        except RuntimeError as exc:
            diffs.append(f"{name}: probe {exc}, op: json.dumps")
            return
        if folder_file:
            if desk.read_bytes() != phone.read_bytes():
                diffs.append(f"{name}: folder path was a file and changed, op: json.dumps")
            return
        desk_file = desk_dir / mod.FILE_NAME
        phone_file = phone_dir / mod.FILE_NAME
        desk_bytes = desk_file.read_bytes() if desk_file.is_file() else None
        phone_bytes = phone_file.read_bytes() if phone_file.is_file() else None
        if desk_bytes != phone_bytes:
            diffs.append(f"{name}: auto-event.json {_mismatch(desk_bytes, phone_bytes)}, op: json.dumps")
        temp_name = Path(mod.FILE_NAME).with_suffix(".tmp").name
        if (desk_dir / temp_name).exists() or (phone_dir / temp_name).exists():
            diffs.append(f"{name}: auto-event.tmp left behind, op: json.dumps")
    finally:
        shutil.rmtree(parent, ignore_errors=True)


def main() -> int:
    args = make_parser("compare event_memory.record").parse_args()
    missing = require_probe(args.probe)
    if missing is not None:
        return missing
    try:
        setup_desktop(args.desktop)
        from photoCulling.services.cullGrade.editing import event_memory
    except Exception as exc:
        from edit_compare_common import not_run
        return not_run(f"desktop import failed: {exc}")

    diffs: list[str] = []
    run_case(diffs, args.probe, event_memory, "none-folder", none=True, row={"light": "day"})
    run_case(diffs, args.probe, event_memory, "empty-name", empty_name=True, row={"light": "day"})
    run_case(diffs, args.probe, event_memory, "folder-is-file", folder_file=True, row={"light": "day"})
    run_case(
        diffs, args.probe, event_memory, "fresh-mixed", photo="DSC0001.JPG",
        row={
            "t": 1.0,
            "light": "daylight",
            "cast": [0.0, -0.0],
            "n": None,
            "ok": True,
            "no": False,
            "warmth": 4,
            "big": int("9" * 40),
            "text": "a\"b\\c/\n\t\b\f café \U0001f600 \u0001",
            "finish": {"exposure": 20, "contrast": 0},
            "skin": [55, 26.5, 50],
        },
    )
    run_case(
        diffs, args.probe, event_memory, "noncanonical",
        photo="p.jpg",
        row_text=' { "light" : "day" , "n" : 1.50 , "t" : 1e2 , "z" : -0 , "cast" : [ -0.0 , 0.10 ] } ',
    )
    run_case(
        diffs, args.probe, event_memory, "stale-raw",
        photo="DSC0002.ARW",
        row={"light": "daylight", "start": "adobe"},
        initial={
            "DSC0001.ARW": {"light": "daylight", "finish": {"exposure": 4}},
            "DSC0001.JPG": {"light": "daylight", "finish": {"exposure": 20}},
            "_look": "warm",
            "note.png": {"light": "day"},
        },
    )
    run_case(
        diffs, args.probe, event_memory, "update-inplace",
        photo="DSC0001.JPG",
        row={"light": "night", "warmth": 4},
        initial={
            "DSC0001.JPG": {"light": "daylight", "finish": {"exposure": 20}},
            "_look": "warm",
            "note.png": {"light": "day"},
            "DSC0002.ARW": {"light": "daylight", "start": "camera"},
        },
    )
    run_case(
        diffs, args.probe, event_memory, "start-middle",
        photo="a.jpg",
        row={"light": "day", "start": "adobe", "t": 1.5},
    )
    run_case(diffs, args.probe, event_memory, "bad-json", photo="a.jpg", row={"light": "day"}, initial_bytes=b"{")
    run_case(diffs, args.probe, event_memory, "non-dict", photo="b.jpg", row={"light": "day"}, initial_bytes=b"[1, 2]")
    run_case(
        diffs, args.probe, event_memory, "drop-list",
        photo="z.jpg",
        row={"k": 1},
        initial={"_look": "warm", "x.jpg": [1, 2], "y.jpg": {"light": "day"}, "_meta": 1},
    )
    run_case(
        diffs, args.probe, event_memory, "unicode-name",
        photo="caf\u00e9.jpg",
        row={"light": "warm"},
        initial_bytes=b' { "a.jpg" : { "light" : "day" } } ',
    )
    run_case(
        diffs, args.probe, event_memory, "duplicate-keys",
        photo="c.jpg",
        row={"i": 4},
        initial_bytes=b'{"a.jpg": {"i": 1}, "b.jpg": {"i": 2}, "a.jpg": {"i": 3}}',
    )
    run_case(
        diffs, args.probe, event_memory, "raw-exts",
        photo="e.nef",
        row={"light": "night"},
        initial={
            "a.CR3": {"light": "day", "start": "camera"},
            "b.CR3": {"light": "day", "start": "adobe"},
            "c.dng": {"light": "day"},
            "d.JPG": {"light": "day"},
            "_meta": 1,
        },
    )
    cap = event_memory.MAX_ROWS
    run_case(
        diffs, args.probe, event_memory, "trim-append",
        photo="new.jpg",
        row={"i": -1},
        initial={f"p{i:04d}.jpg": {"i": i} for i in range(cap + 2)},
    )
    run_case(
        diffs, args.probe, event_memory, "trim-update-oldest",
        photo="p0000.jpg",
        row={"i": -1},
        initial={f"p{i:04d}.jpg": {"i": i} for i in range(cap + 1)},
    )
    run_case(diffs, args.probe, event_memory, "mkdir-parents", nested=True, photo="q.jpg", row={"light": "night"})
    run_case(
        diffs, args.probe, event_memory, "invalid-utf8",
        photo="a.jpg",
        row={"light": "day"},
        initial_bytes=b"\xff",
    )
    return print_total(diffs)


if __name__ == "__main__":
    raise SystemExit(main())
