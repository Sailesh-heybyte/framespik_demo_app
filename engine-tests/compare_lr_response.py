"""Desktop lr_response against the edit-compose probe.

Numeric payloads of edit-data.bin are compared to lightroom_response.npz and
preset_tables.npz (tobytes of the contiguous array). Every slider is composed
at five values. Stage builders, picture_key, picture_highlights, group_key,
group_table and handles are compared on the same inputs.

    python engine-tests/compare_lr_response.py --desktop <django> --probe <fpk_probe>
"""

from __future__ import annotations

import json
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

import numpy as np

from edit_compare_common import (
    check_f32,
    check_f64,
    make_parser,
    print_total,
    read_px,
    run_probe,
    setup_desktop,
    write_px,
)

ROOT = Path(__file__).resolve().parent
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))

from gen.gen_edit_data import check_lightroom_bytes  # noqa: E402


def f64hex(value) -> str:
    return struct.pack("<d", float(value)).hex()


def to_jsonable(value):
    if isinstance(value, tuple):
        return [to_jsonable(item) for item in value]
    if isinstance(value, list):
        return [to_jsonable(item) for item in value]
    if isinstance(value, (np.floating, np.integer)):
        return value.item()
    return value


def as_stage(row):
    row = list(row)
    if len(row) > 2 and isinstance(row[2], list):
        row[2] = tuple(row[2])
    return tuple(row)


def format_stage(stage) -> str:
    if stage[0] == "grade":
        return f"grade {stage[1]} {f64hex(stage[2])} {f64hex(stage[3])} {f64hex(stage[4])}"
    if stage[0] == "wheel":
        return f"wheel {stage[1]} {f64hex(stage[2])} {f64hex(stage[3])} {f64hex(stage[4])}"
    if stage[0] == "balance":
        return f"balance {f64hex(stage[1])}"
    if stage[0] == "blend":
        return f"blend {f64hex(stage[1])}"
    if len(stage) == 2:
        return f"slider {stage[0]} {f64hex(stage[1])}"
    extra = stage[2]
    if extra and isinstance(extra[0], str):
        return f"slider {stage[0]} {f64hex(stage[1])} {extra[0]} {f64hex(extra[1])}"
    splits = " ".join(f64hex(value) for value in extra)
    return f"slider {stage[0]} {f64hex(stage[1])} splits {splits}"


def five_values(amounts) -> list[float]:
    vals = [float(v) for v in np.asarray(amounts, dtype=np.float64).reshape(-1)]
    neg = sorted(v for v in vals if v < 0.0)
    pos = sorted(v for v in vals if v > 0.0)
    picked = []
    if neg:
        picked.append(neg[0])
        picked.append((neg[0] + neg[1]) / 2.0 if len(neg) > 1 else neg[0] / 2.0)
    if pos:
        picked.append(pos[0] / 2.0)
        picked.append(pos[len(pos) // 2])
        picked.append(pos[-1] * 1.5)
    return picked


def probe_text(diffs, probe, blob, args, label):
    try:
        return run_probe(probe, ["edit-compose", str(blob), *args])
    except RuntimeError as exc:
        diffs.append(f"{label}: probe {exc}")
        return None


def compare_lines(diffs, label, desk_lines, phone_text):
    if phone_text is None:
        return
    phone = phone_text.splitlines()
    if phone != desk_lines:
        diffs.append(f"{label}: stages differ ({len(desk_lines)} desktop, {len(phone)} probe)")


def compare_compose(diffs, probe, blob, stages, label, path):
    lut = lr.compose(tuple(stages))
    phone = probe_text(diffs, probe, blob, ["compose", str(path), json.dumps(to_jsonable(stages))], label)
    if phone is None:
        return
    status = phone.strip()
    if lut is None:
        if status != "none":
            diffs.append(f"{label}: desktop None, probe {status}")
        return
    if status != "ok":
        diffs.append(f"{label}: desktop lut, probe {status}")
        return
    check_f32(diffs, label, lut.tiles, read_px(path))


def compare_group_table(diffs, probe, blob, group, stages, curves, label, path):
    lut = lr.group_table(group, tuple(stages), curves)
    payload = [
        "group-table",
        str(path),
        group,
        json.dumps(to_jsonable(stages)),
        json.dumps(to_jsonable(curves or {})),
    ]
    phone = probe_text(diffs, probe, blob, payload, label)
    if phone is None:
        return
    status = phone.strip()
    if lut is None:
        if status != "none":
            diffs.append(f"{label}: desktop None, probe {status}")
        return
    if status != "ok":
        diffs.append(f"{label}: desktop lut, probe {status}")
        return
    check_f32(diffs, label, lut.tiles, read_px(path))


def main() -> int:
    parser = make_parser("Compare desktop lr_response to the edit-compose probe.")
    args = parser.parse_args()
    setup_desktop(args.desktop)
    global lr
    from photoCulling.services.cullGrade.editing import lr_response as lr

    data = args.desktop / "photoCulling" / "data"
    diffs = []
    with tempfile.TemporaryDirectory(prefix="fpk-lr-") as tmp_name:
        tmp = Path(tmp_name)
        blob = tmp / "edit-data.bin"
        inc = tmp / "adobe_matrices.inc"
        done = subprocess.run(
            [sys.executable, str(ROOT / "gen" / "gen_edit_data.py"), str(args.desktop), str(blob), str(inc)],
            capture_output=True,
            text=True,
        )
        if done.returncode != 0:
            print(done.stderr)
            print("TOTAL differences: NOT RUN")
            print("op: gen_edit_data.py failed")
            return 2
        byte_diffs, info = check_lightroom_bytes(blob, data)
        print(
            f"edit-data.bin {info['size']} bytes, {info['count']} entries, "
            f"sha256 {info['sha256']}, desktop {info['desktop']}"
        )
        print(
            f"numeric payloads: lightroom {info['lightroom_ok']}, preset tables {info['preset_ok']}, "
            f"{len(byte_diffs)} mismatches"
        )
        print(f"neutral omitted: {'yes' if info['neutral_omitted'] else 'NO'}")
        diffs.extend(byte_diffs)
        if not Path(args.probe).is_file():
            for row in diffs:
                print(row)
            print("TOTAL differences: NOT RUN")
            print(f"op: probe is missing ({args.probe}); compose not compared")
            return 2

        view = lr.load()
        meta = probe_text(diffs, args.probe, blob, ["meta"], "meta")
        if meta is not None:
            lines = dict(line.split(" ", 1) for line in meta.splitlines())
            if (view is None) != (lines.get("present") == "0"):
                if view is None or lines.get("present") != "1" or lines.get("space") != view.space or int(lines.get("levels", "0")) != view.levels:
                    diffs.append(
                        f"meta: desktop space={None if view is None else view.space} levels={None if view is None else view.levels} probe {meta.strip()}"
                    )
            elif view is not None and (lines.get("space") != view.space or int(lines.get("levels", "-1")) != view.levels or lines.get("present") != "1"):
                diffs.append(f"meta: desktop {view.space} {view.levels} probe {meta.strip()}")

        amount_names = []
        with np.load(data / "lightroom_response.npz") as tables:
            for key in tables.files:
                if key.startswith("slider/") and key.endswith("/amounts"):
                    amount_names.append(key.split("/")[1])
            amount_names.sort()
            serial = 0

            def path_for():
                nonlocal serial
                serial += 1
                return tmp / f"c{serial}.px"

            for name in amount_names:
                for value in five_values(tables[f"slider/{name}/amounts"]):
                    compare_compose(diffs, args.probe, blob, ((name, float(value)),), f"slider {name} {value}", path_for())
                compare_compose(diffs, args.probe, blob, ((name, 0.0),), f"slider {name} 0", path_for())

        stacks = [
            ("stack sat+vib", (("Saturation", 15.0), ("Vibrance", -35.0))),
            ("stack calibration", (("RedHue", 25.0), ("GreenHue", -15.0), ("BlueSaturation", 40.0))),
            (
                "stack hsl",
                (("HueAdjustmentRed", 30.0), ("SaturationAdjustmentRed", -20.0), ("LuminanceAdjustmentOrange", 10.0)),
            ),
            ("grade shadow", (("grade", "shadow", 15.0, 40.0, 0.25),)),
            ("parametric splits", (("ParametricShadows", 30.0, (10.0, 40.0, 80.0)),)),
            ("contrast pivot", (("Contrast2012", 25.0, ("pivot", 0.2)),)),
            ("whites reach", (("Whites2012", 40.0, ("reach", 0.6)),)),
            ("exposure hold", (("Exposure2012", 5.0),)),
            ("empty", ()),
        ]
        for label, stages in stacks:
            compare_compose(diffs, args.probe, blob, stages, label, path_for())

        light = lr.light_stages({"warmth": 0.1, "tint": -0.05, "vibrance": 0.2, "saturation": 0, "exposure": 0.4}, [1, 0, 2, 0, 0, 0, -3], {"red": [10, 0, -5]}, 0.5)
        phone = probe_text(
            diffs,
            args.probe,
            blob,
            ["light", json.dumps({"warmth": 0.1, "tint": -0.05, "vibrance": 0.2, "saturation": 0, "exposure": 0.4}), json.dumps([1, 0, 2, 0, 0, 0, -3]), json.dumps({"red": [10, 0, -5]}), "0.5"],
            "light",
        )
        compare_lines(diffs, "light", [format_stage(stage) for stage in light], phone)

        tone = lr.tone_stages({"contrast": 0.3, "whites": 0.4, "blacks": -0.2}, [10, -20, 5, 0, 30, 55, 80], -3.1, 0.9)
        phone = probe_text(
            diffs,
            args.probe,
            blob,
            ["tone", json.dumps({"contrast": 0.3, "whites": 0.4, "blacks": -0.2}), json.dumps([10, -20, 5, 0, 30, 55, 80]), "-3.1", "0.9"],
            "tone",
        )
        compare_lines(diffs, "tone", [format_stage(stage) for stage in tone], phone)

        wheels = {
            "regions": {"highlights": [20, 30, 0], "shadows": [200, 10, -5], "global": [0, 0, 15]},
            "balance": 20,
            "blend": 70,
        }
        colour = lr.colour_stages({}, None, wheels, 0.5)
        regions_json = [["highlights", [20, 30, 0]], ["shadows", [200, 10, -5]], ["global", [0, 0, 15]]]
        phone = probe_text(diffs, args.probe, blob, ["colour", json.dumps(regions_json), "70", "20", "0.5"], "colour")
        compare_lines(diffs, "colour", [format_stage(stage) for stage in colour], phone)

        finish = lr.finish_identity(wheels, 0.5)
        phone = probe_text(
            diffs,
            args.probe,
            blob,
            ["finish", json.dumps(wheels["regions"]), "70", "20", "0.5"],
            "finish",
        )
        compare_lines(diffs, "finish", [format_stage(stage) for stage in finish], phone)

        hsl = lr.hsl_stages({"orange": [0, 12.5, 0]}, 1.0)
        phone = probe_text(diffs, args.probe, blob, ["hsl", json.dumps({"orange": [0, 12.5, 0]}), "1"], "hsl")
        compare_lines(diffs, "hsl", [format_stage(stage) for stage in hsl], phone)

        curves = {"blue": [(0.0, 0.0), (0.2, 0.3), (1.0, 1.0)], "rgb": [(0.0, 0.0), (1.0, 1.0)]}
        light_key_stages = lr.light_stages({"warmth": 0.1}, None, None, 1.0)
        desk_key = lr.group_key("light", light_key_stages, curves)
        phone = probe_text(
            diffs,
            args.probe,
            blob,
            ["group-key", "light", json.dumps(to_jsonable(light_key_stages)), json.dumps(to_jsonable(curves))],
            "group-key",
        )
        if phone is not None and phone.rstrip("\n") != desk_key:
            diffs.append("group-key: json text differs")

        seen = {}
        with np.load(data / "preset_tables.npz") as presets:
            for stored in presets["keys"]:
                parsed = json.loads(str(stored))
                group = parsed[0]
                if group in seen:
                    continue
                seen[group] = (parsed, str(stored))
                if len(seen) >= 4:
                    break
        for group, (parsed, stored) in seen.items():
            stages = tuple(as_stage(row) for row in parsed[1])
            curves_i = {channel: [tuple(point) for point in points] for channel, points in parsed[2].items()}
            desk = lr.group_key(group, stages, curves_i)
            if desk != stored:
                diffs.append(f"group-key stored {group}: desktop text differs from the npz key")
            phone = probe_text(
                diffs,
                args.probe,
                blob,
                ["group-key", group, json.dumps(to_jsonable(stages)), json.dumps(to_jsonable(curves_i))],
                f"group-key {group}",
            )
            if phone is not None and phone.rstrip("\n") != desk:
                diffs.append(f"group-key {group}: json text differs")
            compare_group_table(diffs, args.probe, blob, group, stages, curves_i, f"group-table {group}", path_for())
            if group == "tone":
                pivoted = []
                reached = []
                for stage in stages:
                    if stage[0] == "Contrast2012":
                        pivoted.append((stage[0], stage[1], ("pivot", 0.2)))
                    else:
                        pivoted.append(stage)
                    if stage[0] == "Whites2012":
                        reached.append((stage[0], stage[1], ("reach", 0.6)))
                    else:
                        reached.append(stage)
                if any(len(stage) > 2 and stage[2][0] == "pivot" for stage in pivoted):
                    compare_group_table(diffs, args.probe, blob, group, pivoted, curves_i, "group-table tone pivot", path_for())
                if any(len(stage) > 2 and stage[2][0] == "reach" for stage in reached):
                    compare_group_table(diffs, args.probe, blob, group, reached, curves_i, "group-table tone reach", path_for())

        response = lr.load()
        handle_cases = [
            ("handles saturation", (("Saturation", 10.0), ("grade", "shadow", 15.0, 40.0, 0.0))),
            ("handles missing", (("NoSuch", 1.0),)),
            ("handles wheel", (("wheel", "global", 0.0, 0.0, 1.0),)),
            ("handles empty", ()),
        ]
        for label, stages in handle_cases:
            desk = "1" if lr.handles(tuple(stages), response) else "0"
            phone = probe_text(diffs, args.probe, blob, ["handles", json.dumps(to_jsonable(stages))], label)
            if phone is not None and phone.strip() != desk:
                diffs.append(f"{label}: desktop {desk} probe {phone.strip()}")

        samples = [
            np.zeros((8, 8, 3), np.float32),
            np.stack(
                [
                    np.broadcast_to(np.linspace(0.0, 1.0, 32, dtype=np.float32), (32, 32)),
                    np.broadcast_to(np.linspace(0.0, 1.0, 32, dtype=np.float32)[:, None], (32, 32)),
                    np.full((32, 32), 0.25, np.float32),
                ],
                axis=-1,
            ),
        ]
        if args.photos and args.photos.exists():
            try:
                from PIL import Image

                paths = [args.photos] if args.photos.is_file() else sorted(p for p in args.photos.iterdir() if p.is_file())
                for path in paths[:3]:
                    image = Image.open(path).convert("RGB")
                    samples.append(np.asarray(image, dtype=np.float32) / 255.0)
            except Exception as exc:
                diffs.append(f"photos: {exc}")
        for index, image in enumerate(samples):
            exposure = 0.25 if index == 0 else 0.0
            desk_key = lr.picture_key(image, exposure)
            desk_high = lr.picture_highlights(image, exposure)
            px = path_for()
            write_px(px, image)
            phone = probe_text(diffs, args.probe, blob, ["picture", str(px), f64hex(exposure)], f"picture {index}")
            if phone is None:
                continue
            parts = phone.split()
            if len(parts) != 4 or parts[0] != "key" or parts[2] != "high":
                diffs.append(f"picture {index}: probe {phone.strip()}")
                continue
            check_f64(diffs, f"picture-key {index}", desk_key, struct.unpack("<d", bytes.fromhex(parts[1]))[0])
            check_f64(diffs, f"picture-high {index}", desk_high, struct.unpack("<d", bytes.fromhex(parts[3]))[0])

    return print_total(diffs)


if __name__ == "__main__":
    sys.exit(main())
