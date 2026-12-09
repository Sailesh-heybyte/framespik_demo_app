"""Desktop note_scene and warm_scene_maps against the C++ probe.

The probe command is ``edit-auto_scene_notes``. Each side gets its own event
folder. ``auto-event.json`` is compared as bytes (json.dumps). Face boxes are
exact integers. Scene-map JSON is bytes; scene-map PNG pixels use the pixel rule.
"""

from __future__ import annotations

import tempfile
from pathlib import Path

import numpy as np
from PIL import Image

from edit_compare_common import (
    check_pixels,
    iter_photos,
    make_parser,
    print_total,
    require_probe,
    run_probe,
    setup_desktop,
)


def _synthetics(root: Path) -> list[Path]:
    specs = [
        ("grey.jpg", np.full((80, 100, 3), 128, np.uint8)),
        ("warm.jpg", np.full((80, 100, 3), (210, 150, 90), np.uint8)),
        ("red.jpg", np.full((80, 100, 3), (220, 20, 20), np.uint8)),
        ("tint.jpg", np.full((80, 100, 3), (148, 132, 118), np.uint8)),
    ]
    paths = []
    for name, pixels in specs:
        path = root / name
        Image.fromarray(pixels, "RGB").save(path, quality=95)
        paths.append(path)
    return paths


def _store(folder: Path) -> bytes | None:
    path = folder / "auto-event.json"
    if not path.is_file():
        return None
    return path.read_bytes()


def _show(blob: bytes | None) -> str:
    if blob is None:
        return "missing"
    if len(blob) <= 800:
        return repr(blob)
    return repr(blob[:800]) + f"... ({len(blob)} bytes)"


def _compare_store(diffs: list[str], label: str, desk: Path, cpp: Path) -> None:
    left = _store(desk)
    right = _store(cpp)
    if left != right:
        diffs.append(f"{label}: auto-event.json\n  desktop {_show(left)}\n  cpp {_show(right)}")


def _parse_faces(text: str) -> list[list[tuple[int, int, int, int]]]:
    blocks: list[list[tuple[int, int, int, int]]] = []
    current: list[tuple[int, int, int, int]] | None = None
    expect = 0
    for line in text.splitlines():
        if line.startswith("faces "):
            if current is not None and len(current) != expect:
                raise ValueError(f"faces block has {len(current)} rows, wanted {expect}")
            expect = int(line.split()[1])
            current = []
            blocks.append(current)
            continue
        if not line.strip():
            continue
        if current is None:
            raise ValueError(f"face row before a faces line: {line}")
        parts = line.split()
        if len(parts) != 4:
            raise ValueError(f"face row {line}")
        current.append(tuple(int(part) for part in parts))
    if current is not None and len(current) != expect:
        raise ValueError(f"faces block has {len(current)} rows, wanted {expect}")
    return blocks


def _compare_maps(diffs: list[str], desk: Path, cpp: Path) -> None:
    left_dir = desk / "scene-map"
    right_dir = cpp / "scene-map"
    left = sorted(p.name for p in left_dir.iterdir()) if left_dir.is_dir() else []
    right = sorted(p.name for p in right_dir.iterdir()) if right_dir.is_dir() else []
    if left != right:
        diffs.append(f"scene-map names {left} != {right}")
    for name in sorted(set(left) & set(right)):
        a = left_dir / name
        b = right_dir / name
        if name.lower().endswith(".png"):
            check_pixels(
                diffs,
                f"scene-map/{name}",
                np.asarray(Image.open(a)),
                np.asarray(Image.open(b)),
                "scene_map.read",
            )
        elif a.read_bytes() != b.read_bytes():
            diffs.append(f"scene-map/{name}: bytes differ")


def main() -> int:
    parser = make_parser("note_scene and warm_scene_maps")
    args = parser.parse_args()
    missing = require_probe(args.probe)
    if missing is not None:
        return missing
    setup_desktop(args.desktop)
    from photoCulling.services.cullGrade.editing.auto_settings import (
        _faces_for,
        _start_image,
        note_scene,
        warm_scene_maps,
    )

    diffs: list[str] = []
    with tempfile.TemporaryDirectory() as photo_dir, tempfile.TemporaryDirectory() as desk_dir, tempfile.TemporaryDirectory() as cpp_dir:
        desk = Path(desk_dir)
        cpp = Path(cpp_dir)
        photos = _synthetics(Path(photo_dir))
        if args.photos:
            photos.extend(iter_photos(args.photos))

        none = note_scene(photos[0], None)
        try:
            text = run_probe(args.probe, ["edit-auto_scene_notes", "note", str(photos[0]), "-"])
        except RuntimeError as err:
            diffs.append(f"note none: probe {err}")
            text = ""
        if text and (none is not False or text.strip() != "returned 0"):
            diffs.append(f"note none: desktop {none!r} cpp {text.strip()!r}")

        for photo in photos:
            try:
                wrote = note_scene(photo, desk)
            except Exception as err:
                diffs.append(f"note {photo.name}: desktop {err}")
                continue
            try:
                text = run_probe(args.probe, ["edit-auto_scene_notes", "note", str(photo), str(cpp)])
            except RuntimeError as err:
                diffs.append(f"note {photo.name}: probe {err}")
                continue
            flag = text.strip() == "returned 1"
            if wrote is not flag:
                diffs.append(f"note {photo.name}: desktop returned {wrote!r} cpp {text.strip()!r}")
            _compare_store(diffs, f"note {photo.name}", desk, cpp)

        again = note_scene(photos[0], desk)
        try:
            text = run_probe(args.probe, ["edit-auto_scene_notes", "note", str(photos[0]), str(cpp)])
        except RuntimeError as err:
            diffs.append(f"note again: probe {err}")
            text = ""
        if text and (again is not False or text.strip() != "returned 0"):
            diffs.append(f"note again: desktop {again!r} cpp {text.strip()!r}")
        _compare_store(diffs, "note again", desk, cpp)

        try:
            warm_scene_maps(photos, desk)
        except Exception as err:
            diffs.append(f"warm: desktop {err}")
        try:
            text = run_probe(args.probe, ["edit-auto_scene_notes", "warm", str(cpp), *[str(p) for p in photos]])
            blocks = _parse_faces(text)
        except (RuntimeError, ValueError) as err:
            diffs.append(f"warm: probe {err}")
            blocks = None
        if blocks is not None:
            if len(blocks) != len(photos):
                diffs.append(f"warm: {len(blocks)} face blocks, wanted {len(photos)}")
            for photo, found in zip(photos, blocks or []):
                try:
                    boxes = [tuple(int(v) for v in box) for box in _faces_for(photo, _start_image(photo))]
                except Exception as err:
                    diffs.append(f"faces {photo.name}: desktop {err}")
                    continue
                if boxes != found:
                    diffs.append(f"faces {photo.name}: desktop {boxes} cpp {found}")
        _compare_maps(diffs, desk, cpp)

    return print_total(diffs)


if __name__ == "__main__":
    raise SystemExit(main())
