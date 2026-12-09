"""panel_to_engine against desktop v5.0.3.

The probe reads the same JSON the desktop parses, then both set ``strength``
from the same token. Output is ``json.dumps([grade, curve, develop])``.
"""

from __future__ import annotations

import json
import tempfile
from pathlib import Path

from edit_compare_common import make_parser, not_run, print_total, require_probe, run_probe, setup_desktop


def strength_token(value) -> str:
    if value is True:
        return "true"
    if value is False:
        return "false"
    if value is None:
        return "null"
    if isinstance(value, float):
        return repr(value)
    return str(value)


def assign_strength(edit: dict, token: str) -> None:
    if token == "true":
        edit["strength"] = True
    elif token == "false":
        edit["strength"] = False
    elif token == "null":
        edit["strength"] = None
    else:
        edit["strength"] = float(token)


def desktop_json(panel, edit: dict, with_crop: bool) -> str:
    if with_crop:
        grade, curve, develop = panel.panel_to_engine(edit)
    else:
        grade = panel.engine_grade(edit)
        curve = panel.curve_payload(edit)
        develop = panel.develop_payload(edit, False)
    return json.dumps([grade, curve, develop], ensure_ascii=True)


def synthetic_cases():
    vivid = {
        "exposure": 20,
        "contrast": 10,
        "profile": "vivid",
        "hsl": {"red": {"hue": 12, "saturation": -8, "luminance": 0}},
        "hslOn": False,
        "sharpen": 40,
        "curves": {"luma": [[0, 0], [0.5, 0.6], [1, 1]]},
        "crop": {"left": 0.1, "top": 0, "right": 0.9, "bottom": 1, "angle": -1.5},
    }
    masks = [
        {"name": "Face", "kind": "radial", "left": 0.1, "top": 0.2, "right": 0.4, "bottom": 0.6, "feather": 40,
         "exposure": 0.25, "saturation": 10, "inverted": True},
        {"name": "Sky", "kind": "region:sky", "zeroX": 0.5, "zeroY": 0.0, "fullX": 0.5, "fullY": 1.0, "exposure": -0.5},
        {"kind": "region:foliage", "left": 0, "top": 0, "right": 1, "bottom": 1, "contrast": 5},
        {"kind": "region:nope", "left": 0, "top": 0, "right": 1, "bottom": 1, "contrast": 5},
        {"kind": "linear", "zeroX": 0, "zeroY": 0, "fullX": 1, "fullY": 1, "highlights": -20},
        {"kind": "subject", "left": 0.1, "top": 0.1, "right": 0.2, "bottom": 0.2, "on": False, "exposure": 1},
        {"kind": "subject", "left": 0.1, "top": 0.1, "right": 0.11, "bottom": 0.5, "exposure": 1},
        {"kind": "radial", "left": 0, "top": 0, "right": 0.01, "bottom": 1, "exposure": 1},
        {"kind": "radial", "left": 0.2, "top": 0.2, "right": 0.8, "bottom": 0.8, "exposure": 0.1, "name": "ninth"},
    ]
    rows = [
        ("empty", {}, 100, True),
        ("vivid-crop", vivid, 100, True),
        ("monochrome", {"profile": "monochrome"}, 50, True),
        ("monochrome-off", {"profile": "monochrome", "profileOn": False, "saturation": 10}, 100, True),
        ("monochrome-padded", {"profile": "  monochrome  ", "contrast": 1}, 100, True),
        ("monochrome-plus", {"profile": "monochrome", "contrast": 10, "saturation": 30}, 100, True),
        ("standard-light-off", {"profile": "standard", "lightOn": False, "exposure": 5, "contrast": 3}, 100, True),
        ("profiles", {"profile": "portrait", "exposure": 1}, 100, True),
        ("adobe-color", {"profile": "adobe-color"}, 100, True),
        ("embedded", {"profile": "embedded"}, 100, True),
        ("landscape", {"profile": "landscape", "clarity": 4}, 100, True),
        ("neutral", {"profile": "neutral"}, 100, True),
        ("adobe-standard", {"profile": "adobe-standard"}, 100, True),
        ("unknown-profile", {"profile": "foo"}, 100, True),
        ("exposure-binary", {"exposure": 1.225}, 100, True),
        ("exposure-neg-zero", {"exposure": -0.004}, 100, True),
        ("exposure-small", {"exposure": 0.005}, 100, True),
        ("strength-half-even-down", {}, 50.5, True),
        ("strength-half-even-up", {}, 51.5, True),
        ("strength-low", {"contrast": 4}, -5, True),
        ("strength-high", {"contrast": 4}, 150, True),
        ("strength-zero", {"contrast": 4}, 0, True),
        ("strength-true", {"contrast": 4}, True, True),
        ("strength-false", {"contrast": 4}, False, True),
        ("strength-null", {"contrast": 4}, None, True),
        ("groups-off", {"wbOn": False, "warmth": 12, "tint": -3, "fade": 4, "highlightTone": 0, "shadowTone": -2}, 100, True),
        ("curves-off", {"curvesOn": False, "curves": {"luma": [[0, 0], [0.2, 0.9], [1, 1]]}}, 100, True),
        ("curves-straight", {"curves": {"luma": [[0, 0], [1, 1]], "red": [[0.2, 0.2001], [1, 1], [0, 0]]}}, 100, True),
        ("curves-tie", {"curves": {"blue": [[0.5, 0.504], [0, 0], [1, 1]]}}, 100, True),
        ("curves-sort", {"curves": {"luma": [[0.5, 0.2], [0.5, 0.9], [0, 0], [1, 1]]}}, 100, True),
        ("parametric-null-split", {"parametric": {"shadows": -10, "lights": 0, "shadowSplit": None}}, 100, True),
        ("orient-flip", {"orientation": {"rotate": -90, "flip": True}}, 100, True),
        ("orient-45", {"orientation": {"rotate": 45.5, "flip": 0}}, 100, True),
        ("look", {"profile": "A" * 32, "profileAmount": 80}, 100, True),
        ("look-lower", {"profile": "a" * 32, "profileAmount": 80}, 100, True),
        ("look-default-amount", {"profile": "B952C231111CD8E0ECCF14B86BAA7077"}, 100, True),
        ("look-amount-ends", {"profile": "A" * 32, "profileAmount": 250}, 100, True),
        ("look-amount-zero", {"profile": "A" * 32, "profileAmount": 0}, 100, True),
        ("look-amount-null", {"profile": "A" * 32, "profileAmount": None}, 100, True),
        ("creative-mono-flag", {"profile": "B952C231111CD8E0ECCF14B86BAA7077", "monochrome": True,
                               "grayMixer": {"red": 10, "blue": -5}, "hslOn": True}, 100, True),
        ("creative-mono-hsl-off", {"profile": "monochrome", "grayMixer": {"red": 10}, "hslOn": False}, 100, True),
        ("masks", {"masksOn": True, "maskAmount": 80, "masks": masks}, 100, True),
        ("masks-off", {"masksOn": False, "masks": masks, "maskAmount": 80}, 100, True),
        ("mask-amount-zero", {"masks": masks, "maskAmount": 0}, 100, True),
        ("noise", {"noiseLuma": 20, "noiseLumaDetail": 40}, 100, True),
        ("noise-defaults", {"noiseLuma": 10}, 100, True),
        ("noise-negative", {"noiseLuma": -5}, 100, True),
        ("lensfx", {"lensVignette": -15, "defringePurple": 3}, 100, True),
        ("lens-mid-only", {"lensVignetteMid": 20}, 100, True),
        ("persp", {"perspRotate": -1.25, "perspScale": 110, "transformOn": True}, 100, True),
        ("persp-default", {"transformOn": True}, 100, True),
        ("hsl", {"hsl": {"orange": {"hue": 0, "sat": 5, "lum": -2}, "red": {"hue": 0, "saturation": 0, "luminance": 0}}}, 100, True),
        ("grade-wheel", {"grading": {"shadows": {"hue": 59, "sat": 7, "lum": 0},
                                    "midtones": {"on": False, "hue": 10, "sat": 10, "lum": 0},
                                    "blending": 100, "balance": -4}}, 100, True),
        ("detail", {"sharpen": 40, "sharpenRadius": 1.2, "sharpenDetail": 30, "sharpenMask": 10, "noiseColor": 5}, 100, True),
        ("calibration", {"calRedHue": 3, "calBlueSat": -1}, 100, True),
        ("effects", {"vignette": -23, "vignetteMid": 46, "vignetteFeather": 100, "vignetteRound": -35,
                     "grain": 25, "grainSize": 37, "grainRough": 45}, 100, True),
        ("grain-zero", {"grain": 0, "vignette": 0}, 100, True),
        ("lens-flags", {"lensCa": True, "lensProfile": False}, 100, True),
        ("crop-off", {"cropOn": False, "crop": {"left": 0.1, "top": 0, "right": 0.9, "bottom": 1}}, 100, True),
        ("crop-whole", {"crop": {"left": 0, "top": 0, "right": 1, "bottom": 1, "angle": 0}}, 100, True),
        ("crop-tiny-angle", {"crop": {"left": 0, "top": 0, "right": 1, "bottom": 1, "angle": 0.004}}, 100, True),
        ("crop-small", {"crop": {"left": 0.0, "top": 0.0, "right": 0.01, "bottom": 0.5}}, 100, True),
        ("uncut", {"vignette": -10, "crop": {"left": 0.2, "top": 0, "right": 1, "bottom": 1}}, 100, False),
        ("uncut-skipped", {"contrast": 1, "crop": {"left": 0.2, "top": 0, "right": 1, "bottom": 1}}, 100, False),
    ]
    return rows


def preset_paths(desktop: Path, extra: Path | None):
    found = []
    built = desktop / "photoCulling" / "data" / "presets"
    if built.is_dir():
        found.extend(sorted(built.glob("*.xmp")))
        found.extend(sorted(built.glob("*.lrtemplate")))
    if extra is None:
        return found
    if extra.is_file():
        found.append(extra)
        return found
    if extra.is_dir():
        for pattern in ("*.xmp", "*.lrtemplate"):
            found.extend(sorted(extra.glob(pattern)))
    return found


def one_case(probe, panel, folder: Path, name: str, payload, strength, with_crop: bool, diffs: list[str]) -> None:
    if isinstance(payload, dict):
        text = json.dumps(payload)
    else:
        text = payload
    path = folder / f"{name}.json"
    path.write_text(text, encoding="utf-8")
    raw = json.loads(text)
    edit = raw if isinstance(raw, dict) else {}
    token = strength_token(strength)
    assign_strength(edit, token)
    try:
        desk = desktop_json(panel, edit, with_crop)
    except Exception as error:
        diffs.append(f"{name}: desktop panel_to_engine {error}")
        return
    args = ["edit-panel", str(path), token]
    if not with_crop:
        args.append("0")
    try:
        phone = run_probe(probe, args).strip()
    except (OSError, RuntimeError) as error:
        diffs.append(f"{name}: probe {error}")
        return
    if phone != desk:
        diffs.append(f"{name}: panel_to_engine json differs\n desktop: {desk}\n probe:   {phone}")


def main() -> int:
    parser = make_parser("panel_to_engine against desktop v5.0.3")
    args = parser.parse_args()
    missing = require_probe(args.probe)
    if missing is not None:
        return missing
    setup_desktop(args.desktop)
    try:
        from photoCulling.services.cullGrade.editing import edit_presets, panel
    except Exception as error:
        return not_run(f"desktop import failed: {error}")
    diffs: list[str] = []
    with tempfile.TemporaryDirectory(prefix="fpk-panel-") as folder_name:
        folder = Path(folder_name)
        for name, edit, strength, with_crop in synthetic_cases():
            one_case(args.probe, panel, folder, name, edit, strength, with_crop, diffs)
        one_case(args.probe, panel, folder, "not-a-dict", "[]", 40, True, diffs)
        for path in preset_paths(args.desktop, args.presets):
            try:
                text = path.read_text(encoding="utf-8", errors="ignore")
                if path.suffix.lower() == ".lrtemplate":
                    preset = edit_presets.parse_lrtemplate(text, path.stem)
                else:
                    preset = edit_presets.parse_xmp_preset(text, path.stem)
            except edit_presets.PresetError as error:
                diffs.append(f"{path.name}: preset {error}")
                continue
            for strength in (100, 50):
                one_case(args.probe, panel, folder, f"{path.stem}-{strength}", dict(preset.values), strength, True, diffs)
    return print_total(diffs)


if __name__ == "__main__":
    raise SystemExit(main())
