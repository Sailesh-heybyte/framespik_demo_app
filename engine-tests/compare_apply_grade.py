"""Desktop apply_grade against the edit-render probe.

The probe command is ``edit-render <photo> <preset> <strength> <out.png>``.
An optional last argument is the edit-data blob (``load`` / ``loadEditBlob``).
Without it the phone's measured path stays off. The desktop still loads
``lightroom_response.npz`` from the package when that file imports.

Presets are parsed with ``parse_xmp_preset``. ``import_preset`` is not called:
it writes the user preset store. Strength is set on the panel, then
``panel_to_engine`` feeds ``apply_grade``. The same RGB bytes are written as
``.px`` so the probe does not decode the JPEG a second time.

Pixel rule: ``apply_grade``. A difference of 2 or more fails. ±1 on fewer
than 0.1% of pixels is printed and not counted.
"""

from __future__ import annotations

import tempfile
from pathlib import Path

import numpy as np
from PIL import Image

from edit_compare_common import (
    check_pixels,
    make_parser,
    print_total,
    require_probe,
    run_probe,
    setup_desktop,
    write_px,
)

CONTRAST = """<rdf:Description crs:Contrast2012="+30" crs:Exposure2012="+0.50" crs:Saturation="-20" crs:PresetType="Normal">
<crs:Name><rdf:Alt><rdf:li xml:lang="x-default">Contrast</rdf:li></rdf:Alt></crs:Name>
</rdf:Description>
"""

GRAIN = """<rdf:Description crs:GrainAmount="40" crs:GrainSize="30" crs:GrainFrequency="60" crs:PostCropVignetteAmount="-25" crs:PresetType="Normal">
<crs:Name><rdf:Alt><rdf:li xml:lang="x-default">Grain</rdf:li></rdf:Alt></crs:Name>
</rdf:Description>
"""


def synthetic() -> np.ndarray:
    y, x = np.mgrid[0:24, 0:32]
    red = (x * 8).astype(np.uint8)
    green = (y * 10).astype(np.uint8)
    blue = ((x + y) * 4).astype(np.uint8)
    return np.stack([red, green, blue], axis=-1)


def load_rgb(path: Path) -> np.ndarray:
    image = Image.open(path).convert("RGB")
    return np.asarray(image)


def desktop_grade(rgb: np.ndarray, preset_text: str, strength: float):
    from photoCulling.services.cullGrade.editing.edit_presets import parse_xmp_preset
    from photoCulling.services.cullGrade.editing.grade import apply_grade
    from photoCulling.services.cullGrade.editing.panel import panel_to_engine

    preset = parse_xmp_preset(preset_text, "compare")
    values = dict(preset.values)
    values["strength"] = strength
    grade, curve, develop = panel_to_engine(values)
    image = Image.fromarray(np.ascontiguousarray(rgb), "RGB")
    finished = apply_grade(image, grade, curve or "", develop or "", None)
    return np.asarray(finished.convert("RGB"))


def run_case(diffs: list[str], probe, name: str, rgb: np.ndarray, preset_text: str, strength: float, tmp: Path,
             edit_data: str | None) -> None:
    preset_path = tmp / f"{name}.xmp"
    photo_path = tmp / f"{name}.px"
    out_path = tmp / f"{name}.png"
    preset_path.write_text(preset_text, encoding="utf-8")
    write_px(photo_path, np.ascontiguousarray(rgb))
    args = ["edit-render", str(photo_path), str(preset_path), str(strength), str(out_path)]
    if edit_data:
        args.append(edit_data)
    try:
        run_probe(probe, args)
    except RuntimeError as error:
        diffs.append(f"{name}: probe {error}, op: apply_grade")
        return
    if not out_path.is_file():
        diffs.append(f"{name}: probe wrote no png, op: apply_grade")
        return
    phone = np.asarray(Image.open(out_path).convert("RGB"))
    try:
        desk = desktop_grade(rgb, preset_text, strength)
    except Exception as error:
        diffs.append(f"{name}: desktop {error}, op: apply_grade")
        return
    check_pixels(diffs, name, desk, phone, "apply_grade")


def main() -> int:
    parser = make_parser("apply_grade against edit-render")
    parser.add_argument("--edit-data", type=Path, default=None)
    args = parser.parse_args()
    missing = require_probe(args.probe)
    if missing is not None:
        return missing
    setup_desktop(args.desktop)
    edit_data = str(args.edit_data) if args.edit_data else None
    if edit_data is None:
        print("edit-data: not passed; the phone measured path stays off if the blob is not already loaded")
    diffs: list[str] = []
    pictures = [("synthetic", synthetic())]
    if args.photos:
        from edit_compare_common import iter_photos

        for path in iter_photos(args.photos):
            pictures.append((path.stem, load_rgb(path)))
    with tempfile.TemporaryDirectory(prefix="fpk-apply-grade-") as folder:
        tmp = Path(folder)
        for name, rgb in pictures:
            run_case(diffs, args.probe, f"{name}-contrast-100", rgb, CONTRAST, 100, tmp, edit_data)
            run_case(diffs, args.probe, f"{name}-contrast-50", rgb, CONTRAST, 50, tmp, edit_data)
            run_case(diffs, args.probe, f"{name}-contrast-0", rgb, CONTRAST, 0, tmp, edit_data)
            run_case(diffs, args.probe, f"{name}-grain-100", rgb, GRAIN, 100, tmp, edit_data)
    return print_total(diffs)


if __name__ == "__main__":
    raise SystemExit(main())
