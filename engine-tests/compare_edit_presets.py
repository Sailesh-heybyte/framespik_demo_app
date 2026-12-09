"""Desktop vs probe for crs_settings and edit_presets.

The probe command is ``edit-preset``. It prints the panel JSON of one preset
file: name, temperature, tint, and values. That is ``parse_xmp_preset`` (or
``parse_lrtemplate`` / a DNG preset) and therefore ``read_packet``,
``panel_from_fields``, and ``_preset_values``.

Values are exact. A desktop float (``round`` returns a float) may differ by a
relative 1e-12. Dict key order is part of the result.
"""

from __future__ import annotations

import json
import math
import tempfile
from pathlib import Path

from edit_compare_common import make_parser, not_run, print_total, require_probe, setup_desktop

PARTIAL = """<rdf:Description crs:ParametricHighlights="+10" crs:ParametricShadowSplit="30" crs:Exposure2012="1.225" crs:SharpenRadius="1.25" crs:PerspectiveRotate="-12.26" crs:ConvertToGrayscale=" True " crs:CameraProfile="Adobe Color" crs:PresetType="Normal" crs:Temperature="0" crs:Contrast2012="+5">
<crs:ToneCurvePV2012><rdf:Seq><rdf:li>0, 8</rdf:li><rdf:li>128, 100</rdf:li><rdf:li>255, 255</rdf:li></rdf:Seq></crs:ToneCurvePV2012>
<crs:ToneCurvePV2012Blue><rdf:Seq><rdf:li>0, 0</rdf:li><rdf:li>255, 255</rdf:li></rdf:Seq></crs:ToneCurvePV2012Blue>
<crs:Name><rdf:Alt><rdf:li xml:lang="x-default">Partial</rdf:li></rdf:Alt></crs:Name>
</rdf:Description>
"""

LOOK = """<rdf:Description crs:PresetType=" Look " crs:Contrast2012="+1"></rdf:Description>
"""

EMPTY_KELVIN = """<rdf:Description crs:Temperature="0" crs:PresetType="Normal"></rdf:Description>
"""

NOT_PRESET = """<x:xmpmeta></x:xmpmeta>
"""

APOSTROPHE = """<rdf:Description crs:Contrast2012="+3" crs:PresetType="Normal">
<crs:Name><rdf:Alt><rdf:li xml:lang="x-default">Tom&apos;s</rdf:li></rdf:Alt></crs:Name>
</rdf:Description>
"""

LUA = """s = {
 title = "Night Curve",
 settings = {
  Temperature = 4500,
  Tint = 3,
  Exposure2012 = 0.5,
  SharpenRadius = 1.35,
  ToneCurvePV2012Red = { 0, 0, 128, 140, 255, 255 },
  ToneCurvePV2012Green = { 0, 20, 255, 255 },
 },
}
"""

DNG = """<crs:Preset>
 <rdf:Description crs:Name="Day &amp; Night">
  <crs:Parameters>
   <rdf:Description crs:Exposure2012="0.10" crs:Contrast2012="+5" crs:Temperature="3200" crs:Tint="+2">
   </rdf:Description>
  </crs:Parameters>
 </rdf:Description>
</crs:Preset>
"""

SYNTHETIC = {
    "partial.xmp": PARTIAL,
    "look-type.xmp": LOOK,
    "empty-kelvin.xmp": EMPTY_KELVIN,
    "not-preset.xmp": NOT_PRESET,
    "apostrophe.xmp": APOSTROPHE,
    "curves.lrtemplate": LUA,
    "sample.dng": DNG,
}


def panel_of(preset) -> dict:
    return {
        "name": preset.name,
        "temperature": preset.temperature,
        "tint": preset.tint,
        "values": preset.values,
    }


def differ(path: str, left, right, diffs: list[str]) -> None:
    if isinstance(left, bool) or isinstance(right, bool):
        if not (isinstance(left, bool) and isinstance(right, bool) and left == right):
            diffs.append(f"{path}: {left!r} != {right!r}")
        return
    if isinstance(left, (int, float)) and isinstance(right, (int, float)):
        lf = float(left)
        rf = float(right)
        if lf == rf or math.isclose(lf, rf, rel_tol=1e-12, abs_tol=0.0):
            return
        scale = max(abs(lf), abs(rf), 1e-300)
        diffs.append(f"{path}: {left!r} != {right!r} relative {abs(lf - rf) / scale}")
        return
    if isinstance(left, dict) and isinstance(right, dict):
        if list(left) != list(right):
            diffs.append(f"{path}: key order {list(left)!r} != {list(right)!r}")
        for key in left:
            if key not in right:
                diffs.append(f"{path}.{key}: missing on probe")
            else:
                differ(f"{path}.{key}" if path else key, left[key], right[key], diffs)
        for key in right:
            if key not in left:
                diffs.append(f"{path}.{key}: missing on desktop")
        return
    if isinstance(left, list) and isinstance(right, list):
        if len(left) != len(right):
            diffs.append(f"{path}: length {len(left)} != {len(right)}")
            return
        for index, (a, b) in enumerate(zip(left, right)):
            differ(f"{path}[{index}]", a, b, diffs)
        return
    if left != right:
        diffs.append(f"{path}: {left!r} != {right!r}")


def collect(desktop: Path, presets: Path | None, folder: Path) -> list[Path]:
    files: list[Path] = []
    built_in = desktop / "photoCulling" / "data" / "presets"
    if built_in.is_dir():
        files.extend(sorted(built_in.glob("*.xmp")))
    if presets is not None and presets.is_dir():
        files.extend(
            sorted(
                path
                for path in presets.iterdir()
                if path.is_file() and path.suffix.lower() in {".xmp", ".lrtemplate", ".dng"}
            )
        )
    for name, text in SYNTHETIC.items():
        path = folder / name
        path.write_text(text, encoding="utf-8", newline="\n")
        files.append(path)
    return files


def main() -> int:
    parser = make_parser("crs_settings and edit_presets against desktop v5.0.3")
    args = parser.parse_args()
    missing = require_probe(args.probe)
    if missing is not None:
        return missing
    try:
        setup_desktop(args.desktop)
        from photoCulling.services.cullGrade.editing.edit_presets import (
            PresetError,
            parse_lrtemplate,
            parse_xmp_preset,
            preset_from_dng,
        )
    except Exception as error:
        return not_run(f"desktop import failed ({error})")

    import subprocess

    diffs: list[str] = []

    def desktop_of(path: Path):
        text = path.read_text(encoding="utf-8", errors="ignore")
        suffix = path.suffix.lower()
        try:
            if suffix == ".lrtemplate":
                preset = parse_lrtemplate(text, path.stem)
            elif suffix == ".dng":
                _name, xmp = preset_from_dng(text)
                preset = parse_xmp_preset(xmp, path.stem)
            else:
                preset = parse_xmp_preset(text, path.stem)
        except PresetError as error:
            return None, str(error)
        return panel_of(preset), None

    with tempfile.TemporaryDirectory(prefix="fpk-preset-") as temp:
        files = collect(args.desktop, args.presets, Path(temp))
        if not files:
            diffs.append("no preset files")
        for path in files:
            label = path.name
            desk, desk_err = desktop_of(path)
            done = subprocess.run([str(args.probe), "edit-preset", str(path)], capture_output=True, text=True)
            if desk_err is not None:
                if done.returncode == 0:
                    diffs.append(f"{label}: desktop raised {desk_err!r}, probe printed JSON")
                elif desk_err not in (done.stderr or ""):
                    diffs.append(f"{label}: desktop {desk_err!r}, probe stderr {(done.stderr or '').strip()!r}")
                continue
            if done.returncode != 0:
                diffs.append(f"{label}: probe exited {done.returncode}: {(done.stderr or '').strip()}")
                continue
            try:
                phone = json.loads(done.stdout)
            except json.JSONDecodeError as error:
                diffs.append(f"{label}: probe JSON {error}")
                continue
            differ(label, desk, phone, diffs)

    return print_total(diffs)


if __name__ == "__main__":
    raise SystemExit(main())
