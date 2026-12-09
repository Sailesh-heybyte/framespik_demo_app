"""Desktop side of the device edit self-test.

One case per test photo for Auto, then each of the 15 presets at strength 100
and 50. JPEG and CR3 (and the other still extensions the phone lists) both
count: photos in ``--input`` and in ``--input/ARAW``.

Each finished case writes three files the phone's editSelfTest is meant to
match:

- ``cases/<id>.panel.json`` — the panel dict
- ``cases/<id>.xmp`` — the fresh Camera Raw packet
- ``cases/<id>.png`` — the preview pixels

Auto is one event. Scene notes, scene maps, and event memory run in the
desktop order before any photo is edited, and later photos see earlier
records. The memory directory is ``<out>/event`` and is emptied at the start
of the run so a second run starts from the same empty memory as a new folder.

The preview long edge is the desktop color preview, ``COLOR_PREVIEW_EDGE``
(1400) in ``sessions.py``. ``--max-edge 0`` asks for the file's own size.

Run with the desktop pins (``C:\\fpk\\edit-venv``):

    python engine-tests/golden_edit.py --desktop <v5.0.3>/resources/django --presets <test xmp folder> --input <photos> --out <golden>
"""
from __future__ import annotations

import argparse
import copy
import json
import shutil
import sys
import traceback
from pathlib import Path

# The 10 test presets, then the 5 built-ins. Same names and order as the phone case list.
PRESETS = (
    "A3", "B11", "B17", "B25", "B40", "B45", "Sy 4", "Sy 10", "Wedding 4", "Wedding 16",
    "filmic-daylight-hdr", "autumn-portrait", "Interstellar", "T&O", "night-blue",
)
BUILT_INS = frozenset(PRESETS[10:])
EXTS = {".jpg", ".jpeg", ".png", ".cr3", ".arw", ".dng", ".nef", ".raf", ".rw2"}
# sessions.py:145. The color preview the edit screen asks for when size is omitted.
COLOR_PREVIEW_EDGE = 1400
# editCopy.js:9. A preset clears these before its own values land.
SLIDER_KEYS = (
    "warmth", "tint", "exposure", "contrast", "highlights", "shadows", "whites", "blacks",
    "texture", "clarity", "dehaze", "vibrance", "saturation", "fade", "vignette", "grain",
    "highlightTone", "shadowTone",
)


def photos_in(folder: Path):
    found = []
    if not folder.is_dir():
        return found
    for path in folder.iterdir():
        if path.is_file() and path.suffix.lower() in EXTS:
            found.append(path)
    return found


def collect_photos(folder: Path) -> list[Path]:
    photos = photos_in(folder) + photos_in(folder / "ARAW")
    photos.sort(key=lambda path: path.name)
    names = [path.name for path in photos]
    if len(names) != len(set(names)):
        raise SystemExit("golden_edit: two photos share a file name, so case ids would collide")
    return photos


def safe_id(case_id: str) -> str:
    return "".join("_" if char in '<>:"/\\|?*' else char for char in case_id)


def write_text(path: Path, text: str) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    # newline='\n' keeps the desktop packet's LF on Windows.
    with path.open("w", encoding="utf-8", newline="\n") as handle:
        handle.write(text)


def dumps(value) -> str:
    """Python json.dumps: default separators, insertion order, ensure_ascii false."""
    return json.dumps(value, ensure_ascii=False, default=_json_default)


def _json_default(value):
    if type(value).__module__ == "numpy" and hasattr(value, "item"):
        return value.item()
    raise TypeError(f"panel value is not JSON: {type(value).__name__}")


def preset_base() -> dict:
    """editCopy.js:41. Shallow, the same keys the desktop preset apply clears."""
    panel = {key: 0 for key in SLIDER_KEYS}
    panel.update({
        "hsl": {},
        "curves": {"channel": "luma"},
        "grading": {"blending": 50, "balance": 0},
        "parametric": {},
        "grayMixer": {},
        "masks": [],
        "maskAmount": 100,
        "whiteBalance": "asShot",
        "profile": "color",
        "autoStyle": "",
        "autoScene": "",
    })
    return panel


def resolved_values(preset, image_path: Path, raw_exts, as_shot_white, warmth_for, tint_for) -> dict:
    """edit_presets.py:381. The Preset is already loaded; find_preset is not used.

    Test XMPs are not in the desktop preset store, so they have no builtin- or
    user- id. Their id is the case-list name (the file stem). Built-ins keep
    the id ``built_in_presets`` assigns.
    """
    values = copy.deepcopy(preset.values)
    values["preset"] = preset.id
    if preset.temperature is not None:
        if image_path.suffix.lower() in raw_exts:
            shot_kelvin, shot_tint = as_shot_white(image_path)
            values["warmth"] = warmth_for(preset.temperature, shot_kelvin)
            values["tint"] = tint_for(preset.tint or 0, shot_tint)
            values["whiteBalance"] = "custom"
        else:
            values.pop("whiteBalance", None)
    return values


def panel_for_preset(preset, image_path: Path, strength: int, raw_exts, as_shot_white, warmth_for, tint_for) -> dict:
    """editCopy.js:76 presetEdit on the default grade, then this case's strength.

    Strength is the panel field apply_grade scales by. The preset id stays:
    the look is still that preset.
    """
    panel = {"strength": strength, "whiteBalance": "custom", "profile": "color"}
    panel.update(preset_base())
    panel.update(resolved_values(preset, image_path, raw_exts, as_shot_white, warmth_for, tint_for))
    panel["preset"] = preset.id
    panel["strength"] = strength
    return panel


def panel_for_auto(result: dict) -> dict:
    """auto_event.py:199. No stored row, so the profile passed in is color."""
    return {
        "strength": 100,
        "whiteBalance": "asShot",
        "profile": "color",
        **result["values"],
        "preset": "",
        "autoScene": result.get("scene") or "general",
    }


def load_presets(desktop_presets, presets_dir: Path, edit_presets):
    built = edit_presets.built_in_presets()
    loaded = []
    for name in PRESETS:
        if name in BUILT_INS:
            ident = f"builtin-{edit_presets._slug(name)}"
            preset = built.get(ident)
            if preset is None:
                for candidate in built.values():
                    if candidate.name == name:
                        preset = candidate
                        break
            if preset is None:
                raise SystemExit(
                    f"golden_edit: built-in preset {name!r} is not in {desktop_presets} "
                    f"(looked for id {ident})"
                )
            loaded.append(preset)
            continue
        path = presets_dir / f"{name}.xmp"
        if not path.is_file():
            raise SystemExit(f"golden_edit: test preset is missing: {path}")
        try:
            preset = edit_presets.parse_xmp_preset(
                path.read_text(encoding="utf-8", errors="ignore"), path.stem
            )
        except edit_presets.PresetError as exc:
            raise SystemExit(f"golden_edit: {path.name}: {exc}") from exc
        preset.id = name
        loaded.append(preset)
    return loaded


def auto_panels(photos: list[Path], event_dir: Path, style: str, auto_settings, event_memory) -> dict[str, dict | BaseException]:
    """auto_event.py:157-200, without the app photo-state store.

    Every photo is edited. Nothing in this folder was hand-edited. ``style_root``
    is None: no learned touch, the same as a fresh install.
    """
    for source in photos:
        try:
            auto_settings.note_scene(source, event_dir)
        except Exception:
            print(f"golden_edit: note_scene failed for {source.name}", file=sys.stderr)
            traceback.print_exc()
    try:
        auto_settings.warm_scene_maps(photos, event_dir)
    except Exception:
        print("golden_edit: warm_scene_maps failed", file=sys.stderr)
        traceback.print_exc()
    memory = event_memory.load(event_dir)
    ordered = sorted(
        photos,
        key=lambda item: ((memory.get(item.name) or {}).get("t") or float("inf"), item.name),
    )
    panels: dict[str, dict | BaseException] = {}
    for source in ordered:
        try:
            result = auto_settings.auto_values(source, {"profile": "color"}, style, event_dir, None)
            panels[source.name] = panel_for_auto(result)
        except Exception as exc:
            print(f"golden_edit: auto_values failed for {source.name}: {exc}", file=sys.stderr)
            traceback.print_exc()
            panels[source.name] = exc
    return panels


def render_png(photo: Path, panel: dict, dest: Path, max_edge: int | None, corrected_preview, panel_to_engine, normalize_grade, parse_curve, parse_develop) -> None:
    """sessions.py:1775 with fixes 'none': the edit alone, no retouch plan."""
    grade, curve, develop = panel_to_engine(panel)
    image = corrected_preview(
        photo,
        "medium",
        max_edge,
        corrected=True,
        fixes=set(),
        portrait=None,
        grade=normalize_grade(grade),
        curve=parse_curve(curve),
        develop=parse_develop(develop),
    )
    if image.mode != "RGB":
        raise RuntimeError(f"corrected_preview returned mode {image.mode}, expected RGB")
    dest.parent.mkdir(parents=True, exist_ok=True)
    image.save(dest, format="PNG")


def xmp_text(photo: Path, panel: dict, develop_crs, merged_packet) -> str:
    """A photo with no packet yet. Does not write beside the source or into a JPEG."""
    return merged_packet("", None, None, None, develop_crs(panel, photo))


def rel(dest: Path, path: Path) -> str:
    return path.relative_to(dest).as_posix()


def write_case(dest: Path, row: dict, panel: dict, photo: Path, max_edge: int | None, desk) -> None:
    stem = dest / "cases" / safe_id(row["id"])
    panel_path = stem.parent / f"{stem.name}.panel.json"
    xmp_path = stem.parent / f"{stem.name}.xmp"
    png_path = stem.parent / f"{stem.name}.png"
    write_text(panel_path, dumps(panel))
    write_text(xmp_path, xmp_text(photo, panel, desk["develop_crs"], desk["merged_packet"]))
    render_png(
        photo, panel, png_path, max_edge,
        desk["corrected_preview"], desk["panel_to_engine"], desk["normalize_grade"],
        desk["parse_curve"], desk["parse_develop"],
    )
    row["status"] = "ok"
    row["panel"] = rel(dest, panel_path)
    row["xmp"] = rel(dest, xmp_path)
    row["png"] = rel(dest, png_path)


def fail_case(row: dict, exc: BaseException) -> None:
    row["status"] = "error"
    row["error"] = f"{type(exc).__name__}: {exc}"


def manifest_body(rows: list[dict], max_edge: int | None, style: str, status: str, ran: bool) -> dict:
    photos = len({row["photo"] for row in rows})
    ok = sum(1 for row in rows if row.get("status") == "ok")
    return {
        "kind": "edit-self-test",
        "side": "desktop",
        "status": status,
        "ran": ran,
        "maxEdge": max_edge,
        "style": style,
        "photos": photos,
        "ok": ok,
        "failed": len(rows) - ok,
        "cases": rows,
    }


def write_manifest(dest: Path, body: dict) -> None:
    write_text(dest / "manifest.json", dumps(body))


def main() -> int:
    parser = argparse.ArgumentParser(description="Write the desktop edit self-test: panel JSON, XMP, and PNG.")
    parser.add_argument("--input", required=True, help="Folder of test photos. ARAW/ is included.")
    parser.add_argument("--out", required=True, help="Golden directory. Must not be inside --input.")
    parser.add_argument("--desktop", required=True, help="desktop v5.0.3 resources/django")
    parser.add_argument("--presets", type=Path, default=Path(r"C:\fpk\testshots"), help="Folder of the 10 test .xmp files")
    parser.add_argument("--style", default="natural", help="Auto style. The desktop event default is natural.")
    parser.add_argument(
        "--max-edge", type=int, default=COLOR_PREVIEW_EDGE,
        help="Preview long edge. 1400 is the desktop color preview. 0 is the file's own size.",
    )
    args = parser.parse_args()

    folder = Path(args.input).expanduser().resolve()
    if not folder.is_dir():
        raise SystemExit(f"golden_edit: input directory is missing: {folder}")
    dest = Path(args.out).expanduser().resolve()
    if dest == folder or dest.is_relative_to(folder):
        raise SystemExit("golden_edit: --out must not be inside --input")
    desktop = Path(args.desktop).expanduser().resolve()
    marker = desktop / "photoCulling" / "services" / "cullGrade" / "editing" / "panel.py"
    if not marker.is_file():
        raise SystemExit(f"golden_edit: --desktop is not the v5.0.3 django tree: {desktop}")
    presets_dir = Path(args.presets).expanduser().resolve()

    here = Path(__file__).resolve().parent
    if str(here) not in sys.path:
        sys.path.insert(0, str(here))
    from edit_compare_common import setup_desktop

    setup_desktop(desktop)
    from photoCulling.services.cullGrade.editing import auto_settings, edit_presets, event_memory
    from photoCulling.services.cullGrade.editing.auto_color import corrected_preview
    from photoCulling.services.cullGrade.editing.grade import normalize_grade, parse_curve, parse_develop
    from photoCulling.services.cullGrade.editing.panel import panel_to_engine
    from photoCulling.services.cullGrade.imaging.exif_read import as_shot_white
    from photoCulling.services.cullGrade.imaging.open_image import RAW_EXTS
    from photoCulling.services.cullGrade.sidecars.xmp_write import (
        _merged_packet,
        develop_crs,
        tint_for,
        warmth_for,
    )

    presets = load_presets(desktop / "photoCulling" / "data" / "presets", presets_dir, edit_presets)
    photos = collect_photos(folder)
    max_edge = None if args.max_edge == 0 else args.max_edge
    style = args.style
    rows = []
    for photo in photos:
        rows.append({
            "id": f"auto__{photo.name}",
            "photo": str(photo),
            "kind": "auto",
            "event": True,
            "preset": "",
            "strength": None,
            "status": "not-run",
        })
        for name, _preset in zip(PRESETS, presets):
            for strength in (100, 50):
                rows.append({
                    "id": f"preset__{photo.name}__{name}__{strength}",
                    "photo": str(photo),
                    "kind": "preset",
                    "event": False,
                    "preset": name,
                    "strength": strength,
                    "status": "not-run",
                })

    dest.mkdir(parents=True, exist_ok=True)
    event_dir = dest / "event"
    if event_dir.exists():
        shutil.rmtree(event_dir)
    event_dir.mkdir(parents=True)
    write_manifest(dest, manifest_body(rows, max_edge, style, "running", False))
    print(
        f"golden_edit: {len(photos)} photos, {len(rows)} cases, "
        f"max edge {max_edge if max_edge else 'full'}",
        flush=True,
    )

    desk = {
        "corrected_preview": corrected_preview,
        "panel_to_engine": panel_to_engine,
        "normalize_grade": normalize_grade,
        "parse_curve": parse_curve,
        "parse_develop": parse_develop,
        "develop_crs": develop_crs,
        "merged_packet": _merged_packet,
    }
    by_photo = {photo.name: photo for photo in photos}
    autos = auto_panels(photos, event_dir, style, auto_settings, event_memory) if photos else {}
    # Case ids use the list name (A3, T&O, filmic-daylight-hdr). The panel's own
    # preset field is the desktop id (builtin-… for a built-in, the list name for a test XMP).
    preset_of = {name: preset for name, preset in zip(PRESETS, presets)}

    for row in rows:
        photo = by_photo[Path(row["photo"]).name]
        print(f"golden_edit: {row['id']}", flush=True)
        try:
            if row["kind"] == "auto":
                panel = autos.get(photo.name)
                if panel is None:
                    raise RuntimeError("auto_values produced no panel")
                if isinstance(panel, BaseException):
                    raise panel
            else:
                panel = panel_for_preset(
                    preset_of[row["preset"]], photo, int(row["strength"]),
                    RAW_EXTS, as_shot_white, warmth_for, tint_for,
                )
            write_case(dest, row, panel, photo, max_edge, desk)
        except Exception as exc:
            fail_case(row, exc)
            print(f"golden_edit: FAILED {row['id']}: {row['error']}", file=sys.stderr, flush=True)
            traceback.print_exc()

    failed = sum(1 for row in rows if row.get("status") != "ok")
    ran = bool(rows) and failed == 0
    status = "done" if ran else "partial"
    write_manifest(dest, manifest_body(rows, max_edge, style, status, ran))
    print(f"golden_edit: wrote {len(rows) - failed} cases, {failed} failed, manifest {dest / 'manifest.json'}", flush=True)
    return 0 if ran else 1


if __name__ == "__main__":
    raise SystemExit(main())
