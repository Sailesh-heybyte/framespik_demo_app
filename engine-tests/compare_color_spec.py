"""Desktop color_spec.py against fpk_probe edit-color-spec.

Float64 values use a relative tolerance of 1e-12. camera_to_prophoto and hue-sat
deltas are float32 and are compared bit for bit. The probe prints little-endian
hex, the same bytes as struct.pack('<f') and struct.pack('<d').
"""

from __future__ import annotations

import tempfile
from pathlib import Path

import numpy as np

from edit_compare_common import (
    check_f32,
    check_f64,
    float64_bits,
    le_hex,
    make_parser,
    print_total,
    require_probe,
    run_probe,
    setup_desktop,
)

PAIRS = (
    (2000.0, 0.0),
    (2300.0, -60.0),
    (2856.0, 0.0),
    (2900.0, 0.0),
    (3200.0, 25.0),
    (3947.0, 12.0),
    (4150.0, -8.0),
    (5000.0, 0.0),
    (5500.0, -8.0),
    (6504.0, 0.0),
    (7200.0, 20.0),
    (9000.0, 50.0),
    (15000.0, 120.0),
    (50000.0, -150.0),
)

COLOR_A = [0.8664, -0.4056, 0.0403, -0.4565, 1.2378, 0.2453, -0.0301, 0.0889, 0.7157]
COLOR_D65 = [0.7374, -0.2389, -0.0551, -0.5435, 1.3162, 0.2519, -0.1006, 0.1795, 0.6552]
FORWARD_A = [0.5202, 0.3299, 0.1142, 0.2713, 0.6939, 0.0347, 0.1178, 0.0011, 0.7062]
FORWARD_D65 = [0.5131, 0.2978, 0.1534, 0.3018, 0.6520, 0.0462, 0.1360, 0.0023, 0.6867]
AWKWARD_A = [
    0.123456789012345, -0.987654321098765, 0.333333333333333,
    1.000000000000001, 0.5, -0.25,
    1e-12, 2.5, 0.7071067811865476,
]
AWKWARD_B = [0.2, -0.1, 0.05, -0.3, 1.1, 0.2, 0.01, 0.02, 0.8]


def h64(value) -> str:
    return float64_bits(value)


def parse_f64(text: str) -> np.ndarray:
    if len(text) == 0 or len(text) % 16:
        raise ValueError(f"f64 hex {text!r}")
    return np.frombuffer(bytes.fromhex(text), dtype="<f8").copy()


def parse_f32(text: str) -> np.ndarray:
    if len(text) % 8:
        raise ValueError(f"f32 hex length {len(text)}")
    if not text:
        return np.zeros((0,), dtype=np.float32)
    return np.frombuffer(bytes.fromhex(text), dtype="<f4").copy()


def fields(text: str) -> dict[str, str]:
    out = {}
    for line in text.splitlines():
        line = line.strip()
        if not line:
            continue
        key, _, rest = line.partition(" ")
        out[key] = rest
    return out


def probe_fields(probe, args: list[str]) -> dict[str, str]:
    return fields(run_probe(probe, args))


def matrix64(values) -> np.ndarray:
    array = np.array(values, dtype=np.float64).reshape(3, 3)
    return np.ascontiguousarray(array)


def write_profile(path: Path, profile) -> None:
    def matrix_line(key, matrix) -> str:
        if matrix is None:
            return f"{key} -"
        flat = np.ascontiguousarray(np.asarray(matrix, dtype=np.float64).reshape(-1))
        if flat.size != 9 or flat.dtype != np.float64:
            raise TypeError(key)
        return f"{key} {le_hex(flat, np.float64)}"

    def look_line(key, table) -> str:
        if table is None:
            return f"{key} -"
        deltas = np.asarray(table.deltas)
        if deltas.dtype != np.float32:
            raise TypeError(f"{key} deltas are float32")
        flat = np.ascontiguousarray(deltas.reshape(-1))
        return (
            f"{key} {int(table.hue_divisions)} {int(table.sat_divisions)} {int(table.val_divisions)} "
            f"{1 if table.srgb_encoded else 0} {h64(table.min_amount)} {h64(table.max_amount)} "
            f"{le_hex(flat, np.float32)}"
        )

    text = "\n".join(
        [
            f"illuminant1 {int(profile.illuminant_1)}",
            f"illuminant2 {int(profile.illuminant_2)}",
            matrix_line("color1", profile.color_matrix_1),
            matrix_line("color2", profile.color_matrix_2),
            matrix_line("forward1", profile.forward_matrix_1),
            matrix_line("forward2", profile.forward_matrix_2),
            look_line("map1", profile.hue_sat_map_1),
            look_line("map2", profile.hue_sat_map_2),
        ]
    )
    path.write_text(text + "\n", encoding="ascii")


def check_matrix(diffs, name, desk, phone_text: str) -> None:
    if desk is None:
        if phone_text != "none":
            diffs.append(f"{name}: desktop has no matrix, probe returned one")
        return
    if phone_text == "none":
        diffs.append(f"{name}: probe has no matrix")
        return
    check_f64(diffs, name, np.asarray(desk, dtype=np.float64).reshape(3, 3), parse_f64(phone_text).reshape(3, 3))


def check_vec(diffs, name, desk, phone_text: str) -> None:
    check_f64(diffs, name, np.asarray(desk, dtype=np.float64).reshape(-1), parse_f64(phone_text))


def check_look(diffs, name, desk, line: str) -> None:
    parts = line.split(" ")
    if not parts or parts[0] != "look":
        diffs.append(f"{name}: probe look line {line!r}")
        return
    if desk is None:
        if parts != ["look", "none"]:
            diffs.append(f"{name}: desktop has no map, probe returned one")
        return
    if len(parts) == 2 and parts[1] == "none":
        diffs.append(f"{name}: probe has no map")
        return
    if len(parts) != 8:
        diffs.append(f"{name}: probe look line {line!r}")
        return
    hue, sat, val, encoded = (int(parts[i]) for i in range(1, 5))
    if (hue, sat, val, encoded) != (
        int(desk.hue_divisions),
        int(desk.sat_divisions),
        int(desk.val_divisions),
        1 if desk.srgb_encoded else 0,
    ):
        diffs.append(f"{name}: map header {(hue, sat, val, encoded)}")
    check_f64(diffs, f"{name} min", [desk.min_amount], parse_f64(parts[5]))
    check_f64(diffs, f"{name} max", [desk.max_amount], parse_f64(parts[6]))
    check_f32(diffs, f"{name} deltas", np.asarray(desk.deltas, dtype=np.float32), parse_f32(parts[7]))


def both_raise(diffs, name, probe, desk_fn, probe_args) -> None:
    desk = False
    phone = False
    try:
        desk_fn()
    except Exception:
        desk = True
    try:
        run_probe(probe, probe_args)
    except RuntimeError:
        phone = True
    if desk != phone:
        diffs.append(f"{name}: desktop raised {desk}, probe raised {phone}")


def main(argv=None) -> int:
    parser = make_parser("color_spec against desktop v5.0.3")
    args = parser.parse_args(argv)
    missing = require_probe(args.probe)
    if missing is not None:
        return missing
    setup_desktop(args.desktop)
    from photoCulling.services.cullGrade.editing.adobe_tables import LookTable
    from photoCulling.services.cullGrade.editing.camera_raw.color_spec import (
        D50_XY,
        PROPHOTO_TO_XYZ,
        XYZ_TO_PROPHOTO,
        _BRADFORD,
        _blend,
        _illuminant,
        blend_map,
        blend_weight,
        bradford,
        color_matrix,
        color_transform,
        neutral_for_xy,
        temperature_for_neutral,
        xy_for_neutral,
        xy_to_xyz,
        xyz_to_xy,
    )
    from photoCulling.services.cullGrade.editing.camera_raw.dcp import CameraProfile
    from photoCulling.services.cullGrade.editing.camera_raw.temperature import temperature_to_xy

    def make_profile(**kw):
        base = dict(
            path=None,
            camera_model="",
            name="",
            illuminant_1=0,
            illuminant_2=0,
            color_matrix_1=None,
            color_matrix_2=None,
            forward_matrix_1=None,
            forward_matrix_2=None,
            hue_sat_map_1=None,
            hue_sat_map_2=None,
            look_table=None,
            tone_curve=None,
            baseline_exposure_offset=0.0,
            default_black_render=0,
        )
        base.update(kw)
        return CameraProfile(**base)

    color_a = matrix64(COLOR_A)
    color_d65 = matrix64(COLOR_D65)
    forward_a = matrix64(FORWARD_A)
    forward_d65 = matrix64(FORWARD_D65)
    awkward_a = matrix64(AWKWARD_A)
    awkward_b = matrix64(AWKWARD_B)
    deltas_one = np.ascontiguousarray(np.arange(6 * 2 * 1 * 3, dtype=np.float32).reshape(1, 6, 2, 3) * np.float32(0.01))
    deltas_two = np.ascontiguousarray((deltas_one + np.float32(0.25)).astype(np.float32))
    map_one = LookTable(6, 2, 1, deltas_one, True, 0.2, 1.7)
    map_two = LookTable(6, 2, 1, deltas_two, False, -1.0, 3.0)
    map_other = LookTable(6, 3, 1, np.zeros((1, 6, 3, 3), dtype=np.float32), False, 0.25, 1.5)

    profiles = {
        "sony-forward": make_profile(
            illuminant_1=17,
            illuminant_2=21,
            color_matrix_1=color_a,
            color_matrix_2=color_d65,
            forward_matrix_1=forward_a,
            forward_matrix_2=forward_d65,
            hue_sat_map_1=map_one,
            hue_sat_map_2=map_two,
        ),
        "sony-bradford": make_profile(
            illuminant_1=17,
            illuminant_2=21,
            color_matrix_1=color_a,
            color_matrix_2=color_d65,
        ),
        "sony-single": make_profile(
            illuminant_1=17,
            illuminant_2=0,
            color_matrix_1=color_a,
            forward_matrix_1=forward_a,
            hue_sat_map_1=map_one,
        ),
        "sony-flipped": make_profile(
            illuminant_1=21,
            illuminant_2=17,
            color_matrix_1=color_d65,
            color_matrix_2=color_a,
            forward_matrix_1=forward_d65,
            forward_matrix_2=forward_a,
        ),
        "awkward": make_profile(
            illuminant_1=17,
            illuminant_2=21,
            color_matrix_1=awkward_a,
            color_matrix_2=awkward_b,
            hue_sat_map_1=map_one,
            hue_sat_map_2=map_other,
        ),
        "map-two-only": make_profile(
            illuminant_1=17,
            illuminant_2=21,
            color_matrix_1=color_a,
            color_matrix_2=color_d65,
            hue_sat_map_2=map_two,
        ),
        "no-matrix": make_profile(illuminant_1=17, illuminant_2=21),
    }

    diffs: list[str] = []
    probe = args.probe
    held = tempfile.TemporaryDirectory()
    try:
        folder = held.name
        root = Path(folder)
        paths = {}
        for name, profile in profiles.items():
            path = root / f"{name}.txt"
            write_profile(path, profile)
            paths[name] = str(path)

        got = probe_fields(probe, ["edit-color-spec", "constants"])
        check_vec(diffs, "D50_XY", D50_XY, got["d50"])
        check_matrix(diffs, "PROPHOTO_TO_XYZ", PROPHOTO_TO_XYZ, got["prophoto"])
        check_matrix(diffs, "XYZ_TO_PROPHOTO", XYZ_TO_PROPHOTO, got["xyz"])
        check_matrix(diffs, "_BRADFORD", _BRADFORD, got["bradford"])

        for code in list(range(-1, 26)) + [100]:
            phone = probe_fields(probe, ["edit-color-spec", "illuminant", str(code)])
            check_vec(diffs, f"illuminant {code}", [_illuminant(code)], phone["value"])

        xy_samples = [D50_XY, (0.31271, 0.32902), (0.44757, 0.40745), (0.3, 0.3), (0.1, 0.8), (0.64, 0.33)]
        xy_samples.extend(temperature_to_xy(temperature, tint) for temperature, tint in PAIRS)
        for xy in xy_samples:
            tag = f"{xy[0]:.6g},{xy[1]:.6g}"
            phone = probe_fields(probe, ["edit-color-spec", "xy-to-xyz", h64(xy[0]), h64(xy[1])])
            check_vec(diffs, f"xy_to_xyz {tag}", xy_to_xyz(xy), phone["xyz"])

        xyz_samples = [xy_to_xyz(xy) for xy in xy_samples[:6]]
        xyz_samples.extend(
            [
                np.array([0.0, 0.0, 0.0]),
                np.array([-1.0, -1.0, -1.0]),
                np.array([1.0, -2.0, 0.5]),
                np.array([1.0, -2.0, 0.0]),
            ]
        )
        for xyz in xyz_samples:
            phone = probe_fields(
                probe, ["edit-color-spec", "xyz-to-xy", h64(xyz[0]), h64(xyz[1]), h64(xyz[2])]
            )
            desk = xyz_to_xy(np.asarray(xyz, dtype=np.float64))
            check_vec(diffs, "xyz_to_xy", desk, phone["xy"])

        bradford_pairs = [(D50_XY, D50_XY), (D50_XY, xy_samples[1]), (xy_samples[2], xy_samples[3])]
        for source, target in bradford_pairs:
            phone = probe_fields(
                probe,
                [
                    "edit-color-spec",
                    "bradford",
                    h64(source[0]),
                    h64(source[1]),
                    h64(target[0]),
                    h64(target[1]),
                ],
            )
            check_matrix(diffs, "bradford", bradford(source, target), phone["matrix"])

        for weight in (0.0, 1.0, 0.5, 1.0 / 3.0, -0.2):
            for first, second, label in (
                (color_a, color_d65, "both"),
                (color_a, None, "second-missing"),
                (None, color_d65, "first-missing"),
                (None, None, "neither"),
                (awkward_a, awkward_b, "awkward"),
            ):
                phone = probe_fields(
                    probe,
                    [
                        "edit-color-spec",
                        "blend",
                        h64(weight),
                        "-" if first is None else le_hex(first, np.float64),
                        "-" if second is None else le_hex(second, np.float64),
                    ],
                )
                check_matrix(diffs, f"blend {label} {weight}", _blend(first, second, weight), phone["matrix"])

        for name in ("sony-forward", "sony-bradford", "sony-single", "sony-flipped", "awkward", "no-matrix"):
            profile = profiles[name]
            for xy in (D50_XY, xy_samples[1], temperature_to_xy(3947.0, 12.0), temperature_to_xy(2000.0, 0.0)):
                tag = f"{name} {xy[0]:.5g},{xy[1]:.5g}"
                xy_args = [h64(xy[0]), h64(xy[1])]
                phone = probe_fields(probe, ["edit-color-spec", "blend-weight", paths[name], *xy_args])
                check_vec(diffs, f"blend_weight {tag}", [blend_weight(profile, xy)], phone["weight"])
                phone = probe_fields(probe, ["edit-color-spec", "color-matrix", paths[name], *xy_args])
                check_matrix(diffs, f"color_matrix {tag}", color_matrix(profile, xy), phone["matrix"])
                if profile.color_matrix_1 is None and profile.color_matrix_2 is None:
                    both_raise(
                        diffs,
                        f"neutral_for_xy {tag}",
                        probe,
                        lambda xy=xy, profile=profile: neutral_for_xy(profile, xy),
                        ["edit-color-spec", "neutral", paths[name], *xy_args],
                    )
                    continue
                phone = probe_fields(probe, ["edit-color-spec", "neutral", paths[name], *xy_args])
                neutral = neutral_for_xy(profile, xy)
                check_vec(diffs, f"neutral_for_xy {tag}", neutral, phone["neutral"])
                neutral_args = [h64(neutral[0]), h64(neutral[1]), h64(neutral[2])]
                phone = probe_fields(probe, ["edit-color-spec", "xy-neutral", paths[name], *neutral_args])
                check_vec(diffs, f"xy_for_neutral {tag}", xy_for_neutral(profile, neutral), phone["xy"])
                phone = probe_fields(probe, ["edit-color-spec", "temperature-neutral", paths[name], *neutral_args])
                check_vec(
                    diffs,
                    f"temperature_for_neutral {tag}",
                    temperature_for_neutral(profile, neutral),
                    phone["temperature"],
                )

        odd = np.array([0.2, 0.5, 1.0])
        phone = probe_fields(
            probe, ["edit-color-spec", "xy-neutral", paths["sony-bradford"], h64(odd[0]), h64(odd[1]), h64(odd[2])]
        )
        check_vec(diffs, "xy_for_neutral odd", xy_for_neutral(profiles["sony-bradford"], odd), phone["xy"])

        for weight in (0.0, 1.0, 1.0 / 3.0, 1.3, -0.2):
            for name in ("sony-forward", "sony-single", "awkward", "map-two-only", "sony-bradford"):
                phone = probe_fields(probe, ["edit-color-spec", "blend-map", paths[name], h64(weight)])
                check_look(
                    diffs, f"blend_map {name} {weight}", blend_map(profiles[name], weight), "look " + phone["look"]
                )

        for name in ("sony-forward", "sony-bradford", "sony-single", "sony-flipped", "awkward", "map-two-only"):
            for temperature, tint in PAIRS:
                phone = probe_fields(
                    probe, ["edit-color-spec", "transform", paths[name], h64(temperature), h64(tint)]
                )
                desk = color_transform(profiles[name], temperature, tint)
                prefix = f"color_transform {name} {temperature:g} {tint:g}"
                check_f32(diffs, f"{prefix} camera_to_prophoto", desk.camera_to_prophoto, parse_f32(phone["matrix"]))
                check_vec(diffs, f"{prefix} weight", [desk.weight], phone["weight"])
                check_vec(diffs, f"{prefix} neutral", desk.neutral, phone["neutral"])
                check_vec(diffs, f"{prefix} temperature", [desk.temperature], phone["temperature"])
                check_vec(diffs, f"{prefix} tint", [desk.tint], phone["tint"])
                check_look(diffs, f"{prefix} hue_sat_map", desk.hue_sat_map, "look " + phone["look"])

        both_raise(
            diffs,
            "color_transform missing matrix",
            probe,
            lambda: color_transform(profiles["no-matrix"], 5000.0, 0.0),
            ["edit-color-spec", "transform", paths["no-matrix"], h64(5000.0), h64(0.0)],
        )
        return print_total(diffs)
    except Exception as exc:
        diffs.append(f"compare failed: {exc}")
        return print_total(diffs)
    finally:
        held.cleanup()


if __name__ == "__main__":
    raise SystemExit(main())
