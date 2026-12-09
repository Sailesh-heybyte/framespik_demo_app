"""Desktop v5.0.3 against fpk_probe edit-self_test.

The phone writes manifest.json, panels/<id>.json, xmp/<id>.xmp and png/<id>.png.
Auto is one event. A preset panel is editCopy.js presetEdit plus the case strength.
Pixels are corrected_preview at COLOR_PREVIEW_EDGE (1400). The sidecar text is
xmp_write._merged_packet of develop_crs.

Host probe: NOT RUN until fpk_probe exists. This script does not invent a total.
"""

from __future__ import annotations

import os
import re
import shutil
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

import numpy as np
from PIL import Image

from edit_compare_common import (
    check_pixels,
    make_parser,
    print_total,
    require_probe,
    run_probe,
    setup_desktop,
)

EXTS = {".jpg", ".jpeg", ".png", ".cr3", ".arw", ".dng", ".nef", ".raf", ".rw2"}
PRESETS = (
    "A3",
    "B11",
    "B17",
    "B25",
    "B40",
    "B45",
    "Sy 4",
    "Sy 10",
    "Wedding 4",
    "Wedding 16",
    "filmic-daylight-hdr",
    "autumn-portrait",
    "Interstellar",
    "T&O",
    "night-blue",
)
BUILT_IN_FROM = 10
PREVIEW_EDGE = 1400
SLIDERS = (
    "warmth",
    "tint",
    "exposure",
    "contrast",
    "highlights",
    "shadows",
    "whites",
    "blacks",
    "texture",
    "clarity",
    "dehaze",
    "vibrance",
    "saturation",
    "fade",
    "vignette",
    "grain",
    "highlightTone",
    "shadowTone",
)


def photos_in(folder: Path):
    if not folder.is_dir():
        return []
    return [path for path in folder.iterdir() if path.is_file() and path.suffix.lower() in EXTS]


def slug(text: str) -> str:
    body = re.sub(r"[^A-Za-z0-9]+", "-", text).strip("-").lower()[:64]
    return body or "preset"


def preset_base() -> dict:
    # editCopy.js presetBase
    base = {key: 0 for key in SLIDERS}
    base["hsl"] = {}
    base["curves"] = {"channel": "luma"}
    base["grading"] = {"blending": 50, "balance": 0}
    base["parametric"] = {}
    base["grayMixer"] = {}
    base["masks"] = []
    base["maskAmount"] = 100
    base["whiteBalance"] = "asShot"
    base["profile"] = "color"
    base["autoStyle"] = ""
    base["autoScene"] = ""
    return base


def preset_panel(values: dict, strength: int, preset_id: str) -> dict:
    # editCopy.js BASE_GRADE, then presetBase, then resolve_preset values, then strength.
    panel = {"strength": 100, "whiteBalance": "custom", "profile": "color"}
    panel.update(preset_base())
    panel.update(values)
    panel["preset"] = preset_id
    panel["strength"] = strength
    return panel


def differ(path: str, left, right, out: list[str]) -> None:
    if isinstance(left, bool) or isinstance(right, bool):
        if bool(left) != bool(right):
            out.append(f"{path}: {left!r} != {right!r}")
        return
    if isinstance(left, (int, float)) and isinstance(right, (int, float)):
        if type(left) is int and type(right) is int:
            if left != right:
                out.append(f"{path}: {left!r} != {right!r}")
            return
        if float(left) == float(right):
            return
        scale = max(abs(float(left)), abs(float(right)), 1e-300)
        rel = abs(float(left) - float(right)) / scale
        if rel > 1e-12:
            out.append(f"{path}: float64 relative {rel} > 1e-12")
        return
    if isinstance(left, dict) and isinstance(right, dict):
        for key in sorted(set(left) | set(right)):
            if key not in left or key not in right:
                out.append(f"{path}.{key}: missing on one side")
            else:
                differ(f"{path}.{key}", left[key], right[key], out)
        return
    if isinstance(left, list) and isinstance(right, list):
        if len(left) != len(right):
            out.append(f"{path}: length {len(left)} != {len(right)}")
            return
        for index, (a, b) in enumerate(zip(left, right)):
            differ(f"{path}[{index}]", a, b, out)
        return
    if left != right:
        out.append(f"{path}: {left!r} != {right!r}")


def first_text_diff(left: str, right: str) -> str:
    left_lines = left.splitlines()
    right_lines = right.splitlines()
    for index, (a, b) in enumerate(zip(left_lines, right_lines), 1):
        if a != b:
            return f"line {index}: {a[:80]!r} != {b[:80]!r}"
    return f"line count {len(left_lines)} != {len(right_lines)}"


def link_file(src: Path, dest: Path) -> None:
    dest.parent.mkdir(parents=True, exist_ok=True)
    os.link(src, dest)


def find_preset(name: str, presets: Path | None, built_in: Path) -> Path | None:
    if presets is not None:
        found = presets / f"{name}.xmp"
        if found.is_file():
            return found
    bundled = built_in / f"{name}.xmp"
    if bundled.is_file():
        return bundled
    return None


def resolved_values(preset, photo: Path, preset_id: str, raw_exts) -> dict:
    from photoCulling.services.cullGrade.imaging.exif_read import as_shot_white
    from photoCulling.services.cullGrade.sidecars.xmp_write import tint_for, warmth_for

    values = dict(preset.values)
    values["preset"] = preset_id
    if preset.temperature is None:
        return values
    if photo.suffix.lower() in raw_exts:
        shot_kelvin, shot_tint = as_shot_white(photo)
        values["warmth"] = warmth_for(preset.temperature, shot_kelvin)
        values["tint"] = tint_for(preset.tint or 0, shot_tint)
        values["whiteBalance"] = "custom"
    else:
        values.pop("whiteBalance", None)
    return values


def desktop_auto(photos: list[Path], event_dir: Path, folder: Path):
    """auto_event._run's stored edit, without the background thread. Hand edits are kept."""
    from photoCulling.services import sessions
    from photoCulling.services.cullGrade.editing import auto_settings, event_memory
    from photoCulling.services.photo_state import load_folder_state, photo_key, state_root

    event_dir.mkdir(parents=True, exist_ok=True)
    for source in photos:
        try:
            auto_settings.note_scene(source, event_dir)
        except Exception:
            pass
    try:
        auto_settings.warm_scene_maps(photos, event_dir)
    except Exception:
        pass
    memory = event_memory.load(event_dir)
    ordered = sorted(photos, key=lambda item: ((memory.get(item.name) or {}).get("t") or float("inf"), item.name))
    try:
        stored = load_folder_state(state_root(sessions.CACHE), folder)
    except Exception:
        stored = {}
    edits = {}
    kept = set()
    for source in ordered:
        row = stored.get(photo_key(source)) if isinstance(stored, dict) else None
        edit = (row or {}).get("edit") if isinstance(row, dict) else None
        if isinstance(edit, dict) and edit and not edit.get("autoScene"):
            kept.add(str(source))
            continue
        profile = (edit or {}).get("profile") if isinstance(edit, dict) else None
        result = auto_settings.auto_values(source, {"profile": profile or "color"}, "natural", event_dir, None)
        edits[str(source)] = {
            "strength": 100,
            "whiteBalance": "asShot",
            "profile": "color",
            **result["values"],
            "preset": "",
            "autoScene": result.get("scene") or "general",
        }
    return edits, kept


def render_pair(panel: dict, photo: Path):
    from photoCulling.services.cullGrade.editing.auto_color import corrected_preview
    from photoCulling.services.cullGrade.editing.panel import panel_to_engine
    from photoCulling.services.cullGrade.sidecars import xmp_write

    packet = xmp_write._merged_packet("", None, None, None, xmp_write.develop_crs(panel, photo))
    grade, curve, develop = panel_to_engine(panel)
    image = corrected_preview(photo, "medium", PREVIEW_EDGE, grade=grade, curve=curve, develop=develop)
    pixels = np.asarray(image.convert("RGB"))
    return packet, pixels


def main() -> int:
    parser = make_parser("editSelfTest against desktop v5.0.3")
    parser.add_argument("--edit-data", type=Path)
    args = parser.parse_args()
    missing = require_probe(args.probe)
    if missing is not None:
        return missing
    if args.photos is None or not Path(args.photos).is_dir():
        from edit_compare_common import not_run

        return not_run("--photos must be the input folder")
    setup_desktop(args.desktop)
    from photoCulling.services.cullGrade.editing.edit_presets import parse_xmp_preset
    from photoCulling.services.cullGrade.imaging.open_image import RAW_EXTS

    source = Path(args.photos)
    presets = Path(args.presets) if args.presets else Path(r"C:\fpk\testshots")
    built_in = Path(args.desktop) / "photoCulling" / "data" / "presets"
    diffs: list[str] = []
    located = {}
    for index, name in enumerate(PRESETS):
        found = find_preset(name, presets, built_in)
        if found is None:
            located[name] = None
        else:
            located[name] = found

    with tempfile.TemporaryDirectory() as tmp:
        stage = Path(tmp) / "in"
        out = Path(tmp) / "out"
        event = Path(tmp) / "desktop-event"
        try:
            for photo in photos_in(source):
                link_file(photo, stage / photo.name)
            for photo in photos_in(source / "ARAW"):
                link_file(photo, stage / "ARAW" / photo.name)
            (stage / "presets").mkdir(parents=True, exist_ok=True)
            for name, found in located.items():
                if found is not None:
                    shutil.copyfile(found, stage / "presets" / f"{name}.xmp")
        except OSError as error:
            from edit_compare_common import not_run

            return not_run(f"could not hardlink the input ({error})")

        staged = photos_in(stage) + photos_in(stage / "ARAW")
        staged.sort(key=lambda path: path.name)
        probe_args = ["edit-self_test", str(stage), str(out)]
        if args.edit_data:
            probe_args.append(str(args.edit_data))
        try:
            run_probe(args.probe, probe_args)
        except RuntimeError as error:
            from edit_compare_common import not_run

            return not_run(str(error))

        import json

        manifest_path = out / "manifest.json"
        if not manifest_path.is_file():
            diffs.append("manifest.json missing")
            print_total(diffs)
            return 0
        phone = json.loads(manifest_path.read_text(encoding="utf-8"))
        phone_cases = {row.get("id"): row for row in phone.get("cases") or []}
        expected_ids = []
        for photo in staged:
            expected_ids.append(f"auto__{photo.name}")
            for name in PRESETS:
                for strength in (100, 50):
                    expected_ids.append(f"preset__{photo.name}__{name}__{strength}")
        if [row.get("id") for row in phone.get("cases") or []] != expected_ids:
            diffs.append(f"case ids differ: phone {len(phone_cases)} expected {len(expected_ids)}")

        auto_failed = False
        try:
            auto_edits, kept = desktop_auto(staged, event, stage)
        except Exception as error:
            auto_edits, kept = {}, set()
            auto_failed = True
            diffs.append(f"desktop auto event: {error}")

        parsed = {}
        for index, name in enumerate(PRESETS):
            found = located[name]
            if found is None:
                continue
            text = found.read_text(encoding="utf-8", errors="ignore")
            preset = parse_xmp_preset(text, found.stem)
            preset_id = f"builtin-{slug(name)}" if index >= BUILT_IN_FROM else ""
            parsed[name] = (preset, preset_id)

        for photo in staged:
            auto_id = f"auto__{photo.name}"
            phone_row = phone_cases.get(auto_id)
            if not auto_failed:
                desk = auto_edits.get(str(photo))
                if desk is None and str(photo) in kept:
                    if phone_row and phone_row.get("status") == "ran":
                        diffs.append(f"{auto_id}: desktop kept a hand edit; phone wrote a panel")
                elif desk is None:
                    if phone_row and phone_row.get("status") == "ran":
                        diffs.append(f"{auto_id}: phone wrote a panel; desktop did not")
                    else:
                        detail = (phone_row or {}).get("error") or "no phone case"
                        diffs.append(f"{auto_id}: no desktop panel ({detail})")
                else:
                    compare_case(diffs, auto_id, phone_row, desk, photo, out)
            for index, name in enumerate(PRESETS):
                for strength in (100, 50):
                    case_id = f"preset__{photo.name}__{name}__{strength}"
                    phone_row = phone_cases.get(case_id)
                    if name not in parsed:
                        diffs.append(f"{case_id}: preset file missing: {name}")
                        continue
                    preset, preset_id = parsed[name]
                    try:
                        values = resolved_values(preset, photo, preset_id, RAW_EXTS)
                        panel = preset_panel(values, strength, preset_id)
                    except Exception as error:
                        diffs.append(f"{case_id}: desktop preset {error}")
                        continue
                    compare_case(diffs, case_id, phone_row, panel, photo, out)
    print_total(diffs)
    return 0


def compare_case(diffs: list[str], case_id: str, phone_row, panel: dict, photo: Path, out: Path) -> None:
    if not phone_row or phone_row.get("status") != "ran":
        detail = (phone_row or {}).get("error") or "no phone case"
        diffs.append(f"{case_id}: phone {detail}")
        return
    import json

    panel_rel = phone_row.get("panel")
    xmp_rel = phone_row.get("xmp")
    png_rel = phone_row.get("png")
    try:
        packet, pixels = render_pair(panel, photo)
    except Exception as error:
        diffs.append(f"{case_id}: desktop render {error}")
        return
    if not panel_rel or not (out / panel_rel).is_file():
        diffs.append(f"{case_id}: panel file missing")
    else:
        got = json.loads((out / panel_rel).read_text(encoding="utf-8"))
        differ(f"{case_id} panel", panel, got, diffs)
    if not xmp_rel or not (out / xmp_rel).is_file():
        diffs.append(f"{case_id}: xmp file missing")
    else:
        got = (out / xmp_rel).read_bytes().decode("utf-8")
        if got != packet:
            diffs.append(f"{case_id} xmp: {first_text_diff(packet, got)}")
    if not png_rel or not (out / png_rel).is_file():
        diffs.append(f"{case_id}: png file missing")
        return
    try:
        with Image.open(out / png_rel) as image:
            phone_pixels = np.asarray(image.convert("RGB"))
    except Exception as error:
        diffs.append(f"{case_id}: png {error}")
        return
    check_pixels(diffs, f"{case_id} png", pixels, phone_pixels, "renderEdit maxEdge 1400; desktop corrected_preview")


if __name__ == "__main__":
    raise SystemExit(main())
