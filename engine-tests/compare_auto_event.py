"""auto_event._run against the edit-auto-event probe.

Both sides use the photo folder as event_dir. sessions._event_dir, photo_state,
the progress file, threads and resume are not part of this compare. The stored
edit has no placeSeconds.

  python engine-tests/compare_auto_event.py --desktop <django> --probe <fpk_probe> --photos <folder>

--desktop is the directory that contains photoCulling (desktop v5.0.3 resources/django).
"""

from __future__ import annotations

import json
import shutil
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

from edit_compare_common import check_f64, make_parser, not_run, print_total, require_probe, run_probe, setup_desktop  # noqa: E402


def list_images(folder: Path) -> list[Path]:
    from photoCulling.services.cullGrade.imaging.open_image import IMAGE_EXTS

    photos = [path for path in folder.iterdir() if path.is_file() and path.suffix.lower() in IMAGE_EXTS]
    return sorted(photos, key=lambda path: path.name)


def stage(folder: Path, photos: list[Path]) -> Path:
    """A private copy so the two auto-event.json files do not share a directory."""
    dest = Path(tempfile.mkdtemp(prefix="fpk-auto-event-"))
    for photo in photos:
        target = dest / photo.name
        try:
            target.hardlink_to(photo)
        except OSError:
            shutil.copy2(photo, target)
    return dest


def desktop_edits(folder: Path) -> dict:
    from photoCulling.services.cullGrade.editing import auto_settings, event_memory
    from photoCulling.services.cullGrade.editing.edit_styles import normalize_style

    photos = list_images(folder)
    if not photos:
        raise RuntimeError("No photos to edit.")
    style = normalize_style("natural")
    for source in photos:
        try:
            auto_settings.note_scene(source, folder)
        except Exception:
            pass
    try:
        auto_settings.warm_scene_maps(photos, folder)
    except Exception:
        pass
    store = event_memory.load(folder)

    def rank(source: Path):
        row = store.get(source.name) if isinstance(store, dict) else None
        stamp = row.get("t") if isinstance(row, dict) else None
        when = stamp if stamp else float("inf")
        return (when, source.name)

    ordered = sorted(photos, key=rank)
    out_photos = []
    for source in ordered:
        row = {"name": source.name}
        try:
            result = auto_settings.auto_values(source, {"profile": "color"}, style, folder, None)
            values = result.get("values") if isinstance(result, dict) else None
            scene = result.get("scene") if isinstance(result, dict) else None
            edit = {"strength": 100, "whiteBalance": "asShot", "profile": "color"}
            if isinstance(values, dict):
                edit.update(values)
            edit["preset"] = ""
            edit["autoScene"] = scene or "general"
            row["status"] = "edited"
            row["edit"] = edit
        except Exception as ex:
            row["status"] = "failed"
            row["error"] = str(ex)
        out_photos.append(row)
    return {"style": style, "photos": out_photos}


def differ(path: str, left, right, diffs: list[str]) -> None:
    if isinstance(left, bool) or isinstance(right, bool):
        if left is not right:
            diffs.append(f"{path}: {left!r} != {right!r}")
        return
    if isinstance(left, int) and isinstance(right, int) and not isinstance(left, bool) and not isinstance(right, bool):
        if left != right:
            diffs.append(f"{path}: {left!r} != {right!r}")
        return
    if isinstance(left, (int, float)) and isinstance(right, (int, float)):
        if type(left) is not type(right):
            diffs.append(f"{path}: {left!r} ({type(left).__name__}) != {right!r} ({type(right).__name__})")
            return
        check_f64(diffs, path, left, right)
        return
    if isinstance(left, dict) and isinstance(right, dict):
        left_keys = [key for key in left if key != "placeSeconds"]
        right_keys = [key for key in right if key != "placeSeconds"]
        if left_keys != right_keys:
            diffs.append(f"{path}: keys {left_keys} != {right_keys}")
        for key in left_keys:
            if key in right:
                differ(f"{path}.{key}", left[key], right[key], diffs)
        return
    if isinstance(left, list) and isinstance(right, list):
        if len(left) != len(right):
            diffs.append(f"{path}: length {len(left)} != {len(right)}")
        for index, (a, b) in enumerate(zip(left, right)):
            differ(f"{path}[{index}]", a, b, diffs)
        return
    if left != right:
        diffs.append(f"{path}: {left!r} != {right!r}")


def main() -> int:
    parser = make_parser("Compare auto_event edits with the edit-auto-event probe.")
    args = parser.parse_args()
    missing = require_probe(args.probe)
    if missing is not None:
        return missing
    if args.photos is None:
        return not_run("compare_auto_event needs --photos <folder>")
    setup_desktop(args.desktop)
    photos = list_images(Path(args.photos))
    if not photos:
        return not_run("No photos to edit.")
    desk_dir = stage(Path(args.photos), photos)
    phone_dir = stage(Path(args.photos), photos)
    try:
        try:
            desk = desktop_edits(desk_dir)
        except Exception as ex:
            return not_run(f"desktop auto_event failed: {ex}")
        out = phone_dir / "probe-edits.json"
        try:
            run_probe(args.probe, ["edit-auto-event", str(phone_dir), str(out)])
        except Exception as ex:
            return not_run(f"probe edit-auto-event failed: {ex}")
        phone = json.loads(out.read_text(encoding="utf-8"))
    finally:
        shutil.rmtree(desk_dir, ignore_errors=True)
        shutil.rmtree(phone_dir, ignore_errors=True)
    diffs: list[str] = []
    differ("event", desk, phone, diffs)
    return print_total(diffs)


if __name__ == "__main__":
    raise SystemExit(main())
