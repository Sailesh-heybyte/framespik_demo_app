"""Compare desktop edit_styles with the C++ probe.

``apply_style`` returns a panel. It does not render a photo, and it does not
read one. ``<photo>`` is only the probe's required path.

``probe.cpp`` handles ``edit-style`` for style_memory (``residual`` / ``suggest``)
before the registry, and this compare cannot change that file. The command
that reaches ``edit_styles`` is ``edit-edit_styles``. Arguments are
``<name> <photo> [panel.json] [light]``. Omit ``light`` and both sides use
the desktop default ``daylight``.

Numbers this module writes are Python ints (exact). A float it only copies
is float64, compared at 1e-12 relative. Key order is part of the panel.
"""

from __future__ import annotations

import copy
import json
import tempfile
from pathlib import Path

from edit_compare_common import (
    REL_F64,
    iter_photos,
    make_parser,
    print_total,
    require_probe,
    run_probe,
    setup_desktop,
)

BASE = {
    "exposure": 10,
    "vibrance": 8,
    "hsl": {"orange": {"hue": 4, "saturation": -5, "luminance": 6}},
}
CLAMP = {
    "exposure": 10,
    "contrast": 95,
    "clarity": -100,
    "grain": 40,
    "vignette": -40,
    "vibrance": 8,
    "saturation": 3,
    "hsl": {"a": 1},
    "profile": "color",
    "profileOn": False,
}
ENDS = {"contrast": -100, "clarity": 100, "grain": 50, "vignette": 0}
HALF = {"contrast": 0.5, "clarity": 1.5, "grain": 0.5, "vignette": -0.5}
HALF2 = {"contrast": -1.5, "grain": 1.5, "vignette": 0.4}
ORDER = {"z": 1, "contrast": 1, "a": 2}
BOOLS = {"contrast": True, "grain": False}
PROFILE = {"profile": "color", "profileOn": False, "exposure": 1}
FLOAT_COPY = {"exposure": 0.5, "vibrance": 8}
MASKS = {
    "contrast": 10,
    "masks": [
        {"name": "Sky", "warmth": 4, "saturation": 8, "exposure": 1, "box": {"x": 1, "y": 2}},
        {"name": "Subject", "exposure": 0},
        {"kind": "x", "saturation": 3, "warmth": 2, "a": 1},
        {},
    ],
}
MASKS_DICT = {"masks": {"a": 1}}
MASKS_NULL = {"masks": None}
MASKS_EMPTY = {"masks": []}

# style, panel name, panel, light. None omits the probe argument (desktop default).
SUCCESS = []
for _style in ("natural", "bw", "creative", "B&W", "nonsense", "funky", "aesthetic"):
    SUCCESS.append((_style, "base", BASE, "daylight"))
SUCCESS.append(("bw", "base-default-light", BASE, None))
SUCCESS.append(("bw", "base-tungsten", BASE, "tungsten"))
SUCCESS.append(("bw", "base-empty-light", BASE, ""))
SUCCESS.append(("natural", "float-copy", FLOAT_COPY, "daylight"))
SUCCESS.append(("bw", "float-copy", FLOAT_COPY, "daylight"))
for _panel_name, _panel in (
    ("clamp", CLAMP),
    ("ends", ENDS),
    ("half", HALF),
    ("half2", HALF2),
    ("order", ORDER),
    ("bools", BOOLS),
    ("profile", PROFILE),
    ("masks", MASKS),
    ("masks-dict", MASKS_DICT),
    ("masks-null", MASKS_NULL),
    ("masks-empty", MASKS_EMPTY),
    ("empty", {}),
):
    SUCCESS.append(("bw", _panel_name, _panel, "daylight"))
    SUCCESS.append(("natural", _panel_name, _panel, "daylight"))

for _style in (
    "",
    "   ",
    "  B&W  ",
    " BW",
    "Mono ",
    "b&w",
    "blackwhite",
    "black-and-white",
    "mono",
    "monochrome",
    "Bw",
    "BLACK-AND-WHITE",
    "B & W",
    "m\u00f3no",
    "\u00a0bw\u00a0",
    "\u2003mono\u2003",
    "\x1cbw\x1c",
    "blac\u212awhite",
):
    SUCCESS.append((_style, "alias", {}, "daylight"))

# Inputs the desktop rejects. A pair-list panel or mask is not here: that path
# is NOT-PORTED and is named in the log, not scored as a silent success.
ERRORS = [
    ("panel-list", "bw", ["a"], "daylight"),
    ("panel-null", "bw", None, "daylight"),
    ("panel-number", "bw", 5, "daylight"),
    ("mask-int", "bw", {"masks": [1]}, "daylight"),
    ("contrast-null", "bw", {"contrast": None}, "daylight"),
    ("contrast-string", "bw", {"contrast": "10"}, "daylight"),
]


def photo_arg(path: Path | None) -> str:
    """The probe's <photo> string. apply_style does not open it."""
    if path is None:
        return "photo.jpg"
    found = list(iter_photos(path))
    if found:
        return str(found[0])
    return str(path)


def walk(diffs: list[str], path: str, desk, phone) -> None:
    if isinstance(desk, dict) and isinstance(phone, dict):
        if list(desk.keys()) != list(phone.keys()):
            diffs.append(f"{path}: key order {list(phone.keys())} != {list(desk.keys())}, op: apply_style")
        for key in desk:
            if key in phone:
                walk(diffs, f"{path}.{key}", desk[key], phone[key])
        return
    if isinstance(desk, list) and isinstance(phone, list):
        if len(desk) != len(phone):
            diffs.append(f"{path}: length {len(phone)} != {len(desk)}, op: apply_style")
        for index, (left, right) in enumerate(zip(desk, phone)):
            walk(diffs, f"{path}[{index}]", left, right)
        return
    if desk is None or phone is None or isinstance(desk, (bool, str)) or isinstance(phone, (bool, str)):
        if type(desk) is not type(phone) or desk != phone:
            diffs.append(f"{path}: {phone!r} != {desk!r}, op: apply_style")
        return
    if type(desk) is int:
        if type(phone) is not int or phone != desk:
            diffs.append(f"{path}: {phone!r} != {desk!r}, op: apply_style")
        return
    if isinstance(desk, float) and isinstance(phone, (int, float)) and type(phone) is not bool:
        left = float(desk)
        right = float(phone)
        scale = max(abs(left), abs(right), 1e-300)
        rel = abs(left - right) / scale
        if left != right and rel > REL_F64:
            diffs.append(f"{path}: float64 relative {rel} > {REL_F64}, op: apply_style")
        return
    diffs.append(f"{path}: {phone!r} != {desk!r}, op: apply_style")


def run_one(diffs: list[str], probe: str, photo: str, root: Path, index: int, label: str, style: str,
            panel, light, apply_style, normalize_style, styles, default_style) -> None:
    path = root / f"panel_{index}.json"
    path.write_text(json.dumps(panel), encoding="utf-8")
    command = ["edit-edit_styles", style, photo, str(path)]
    if light is not None:
        command.append(light)
    desk_error = None
    desk_norm = None
    desk_panel = None
    try:
        desk_norm = normalize_style(style)
        if light is None:
            desk_panel = apply_style(copy.deepcopy(panel), style)
        else:
            desk_panel = apply_style(copy.deepcopy(panel), style, light)
    except (TypeError, ValueError) as exc:
        desk_error = exc
    try:
        text = run_probe(probe, command)
    except RuntimeError as exc:
        if desk_error is None:
            diffs.append(f"{label}: probe failed ({exc}), op: apply_style")
        return
    if desk_error is not None:
        diffs.append(f"{label}: desktop raised {type(desk_error).__name__}, probe returned a panel, op: apply_style")
        return
    try:
        phone = json.loads(text)
    except json.JSONDecodeError as exc:
        diffs.append(f"{label}: probe JSON {exc}, op: apply_style")
        return
    if phone.get("styles") != list(styles):
        diffs.append(f"{label}: styles {phone.get('styles')!r} != {list(styles)!r}, op: STYLES")
    if phone.get("defaultStyle") != default_style:
        diffs.append(
            f"{label}: defaultStyle {phone.get('defaultStyle')!r} != {default_style!r}, op: DEFAULT_STYLE"
        )
    if phone.get("normalized") != desk_norm:
        diffs.append(f"{label}: normalized {phone.get('normalized')!r} != {desk_norm!r}, op: normalize_style")
    if "panel" not in phone:
        diffs.append(f"{label}: probe JSON has no panel, op: apply_style")
        return
    walk(diffs, label, desk_panel, phone["panel"])


def main() -> int:
    args = make_parser("compare edit_styles.normalize_style and apply_style").parse_args()
    missing = require_probe(args.probe)
    if missing is not None:
        return missing
    setup_desktop(args.desktop)
    from photoCulling.services.cullGrade.editing.edit_styles import (
        DEFAULT_STYLE,
        STYLES,
        apply_style,
        normalize_style,
    )

    photo = photo_arg(args.photos)
    diffs: list[str] = []
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        index = 0
        for style, panel_name, panel, light in SUCCESS:
            label = f"{style!r} {panel_name} light={light!r}"
            run_one(
                diffs, args.probe, photo, root, index, label, style, panel, light, apply_style, normalize_style,
                STYLES, DEFAULT_STYLE,
            )
            index += 1
        for name, style, panel, light in ERRORS:
            run_one(
                diffs, args.probe, photo, root, index, name, style, panel, light, apply_style, normalize_style,
                STYLES, DEFAULT_STYLE,
            )
            index += 1
    return print_total(diffs)


if __name__ == "__main__":
    raise SystemExit(main())
