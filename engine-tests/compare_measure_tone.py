"""Desktop v5.0.3 camera_raw.tone and camera_raw.measure against edit-measure-tone.

Host probe was not run from the port. This script is what the integrator runs.
"""

from __future__ import annotations

import json
import os
import struct
import tempfile
from pathlib import Path

import numpy as np
from PIL import Image

from edit_compare_common import (
    check_f32,
    check_f64,
    make_parser,
    print_total,
    read_px,
    require_probe,
    run_probe,
    setup_desktop,
    write_px,
)


def stops_arg(value: float) -> str:
    return "hex:" + struct.pack("<d", float(value)).hex()


def attempt(diffs: list[str], name: str, fn) -> None:
    try:
        fn()
    except Exception as exc:  # noqa: BLE001 - one failed op should not hide the rest
        diffs.append(f"{name}: {exc}")


def main() -> int:
    parser = make_parser("Compare camera_raw tone and measure with the C++ probe.")
    parser.add_argument("--raw", type=Path, help="optional raw file for samples")
    parser.add_argument("--export", type=Path, help="Lightroom JPEG paired with --raw")
    args = parser.parse_args()
    missing = require_probe(args.probe)
    if missing is not None:
        return missing
    setup_desktop(args.desktop)
    from photoCulling.services.cullGrade.editing.camera_raw import measure, tone

    diffs: list[str] = []
    with tempfile.TemporaryDirectory(prefix="fpk-measure-tone-") as tmp:
        work = Path(tmp)
        os.environ["FRAMESPIK_WORKSPACE_DATA_DIR"] = str(work)
        if "DJANGO_DB_PATH" in os.environ:
            del os.environ["DJANGO_DB_PATH"]
        tone.forget_base_curve()

        def case_approx() -> None:
            out = work / "approx.px"
            run_probe(args.probe, ["edit-measure-tone", "approx", str(out)])
            check_f32(diffs, "approximate", tone.APPROXIMATE_BASE_CURVE, read_px(out))

        def case_tables() -> None:
            approx = tone.APPROXIMATE_BASE_CURVE
            out = work / "table-approx.px"
            src = work / "approx-knots.px"
            write_px(src, approx)
            run_probe(args.probe, ["edit-measure-tone", "curve-table", str(src), str(out)])
            check_f32(diffs, "curve_table approximate", tone.curve_table(approx), read_px(out))

            knots = np.array(
                [[1.0, 1.0], [0.0, 0.0], [0.25, 0.2], [0.5, 0.55], [0.75, 0.8]],
                dtype=np.float64,
            )
            write_px(work / "knots64.px", knots)
            run_probe(
                args.probe,
                ["edit-measure-tone", "curve-table", str(work / "knots64.px"), str(work / "table64.px")],
            )
            check_f32(diffs, "curve_table float64 knots", tone.curve_table(knots), read_px(work / "table64.px"))

            knots32 = np.array([[0.0, 0.0], [0.5, 0.4], [0.5, 0.4], [1.0, 1.0]], dtype=np.float32)
            write_px(work / "knots32.px", knots32)
            run_probe(
                args.probe,
                ["edit-measure-tone", "curve-table", str(work / "knots32.px"), str(work / "table32.px")],
            )
            check_f32(diffs, "curve_table tied equal y", tone.curve_table(knots32), read_px(work / "table32.px"))

        def case_exposure() -> None:
            rgb = np.array(
                [
                    [
                        [0.4, 0.2, 0.1],
                        [0.0, 0.0, 0.0],
                        [0.2, 0.2, 0.2],
                        [1.2, -0.25, 0.5],
                    ]
                ],
                dtype=np.float32,
            )
            write_px(work / "exp-f32.px", rgb)
            for name, stops in (("0", 0.0), ("neg0", -0.0), ("0.5", 0.5), ("-1", -1.0), ("0.1", 0.1)):
                out = work / f"exp-f32-{name}.px"
                run_probe(
                    args.probe,
                    ["edit-measure-tone", "exposure", stops_arg(stops), str(work / "exp-f32.px"), str(out)],
                )
                check_f32(diffs, f"exposure_gain f32 stops {name}", tone.exposure_gain(rgb, stops), read_px(out))
            wide = rgb.astype(np.float64)
            write_px(work / "exp-f64.px", wide)
            out = work / "exp-f64-out.px"
            run_probe(
                args.probe,
                ["edit-measure-tone", "exposure", stops_arg(0.5), str(work / "exp-f64.px"), str(out)],
            )
            check_f64(diffs, "exposure_gain f64 stops 0.5", tone.exposure_gain(wide, 0.5), read_px(out))

        def case_apply_point_base() -> None:
            table = tone.curve_table(tone.APPROXIMATE_BASE_CURVE)
            pixel = np.array([[[0.4, 0.2, 0.1]]], dtype=np.float32)
            image = np.array(
                [
                    [[0.4, 0.2, 0.1], [0.0, 0.0, 0.0]],
                    [[1.0, 0.5, 0.5], [0.2, 0.8, 0.3]],
                ],
                dtype=np.float32,
            )
            short = np.linspace(0.0, 1.0, 2048, dtype=np.float64).astype(np.float32)
            write_px(work / "pixel.px", pixel)
            write_px(work / "image.px", image)
            write_px(work / "table4096.px", table.reshape(-1, 1))
            write_px(work / "table2048.px", short.reshape(-1, 1))
            for label, rgb, table_path, samples in (
                ("pixel", pixel, work / "table4096.px", table),
                ("image", image, work / "table4096.px", table),
                ("short", image, work / "table2048.px", short),
            ):
                out = work / f"apply-{label}.px"
                run_probe(args.probe, ["edit-measure-tone", "apply", str(work / ("pixel.px" if label == "pixel" else "image.px")), str(table_path), str(out)])
                check_f32(diffs, f"apply_rgb_tone {label}", tone.apply_rgb_tone(rgb, samples), read_px(out))
            out = work / "point.px"
            run_probe(args.probe, ["edit-measure-tone", "point", str(work / "pixel.px"), str(work / "table4096.px"), str(out)])
            check_f32(diffs, "point_curve", tone.point_curve(pixel, table), read_px(out))
            wide = pixel.astype(np.float64)
            write_px(work / "pixel64.px", wide)
            out = work / "point64.px"
            run_probe(args.probe, ["edit-measure-tone", "point", str(work / "pixel64.px"), str(work / "table4096.px"), str(out)])
            check_f32(diffs, "point_curve float64", tone.point_curve(wide, table), read_px(out))
            out = work / "base-none.px"
            run_probe(args.probe, ["edit-measure-tone", "base-tone", str(work / "pixel.px"), "-", str(out)])
            check_f32(diffs, "base_tone none", tone.base_tone(pixel, None), read_px(out))
            profile = np.array([[0.0, 0.0], [0.2, 0.15], [0.7, 0.8], [1.0, 1.0]], dtype=np.float64)
            write_px(work / "profile-curve.px", profile)
            out = work / "base-profile.px"
            run_probe(
                args.probe,
                ["edit-measure-tone", "base-tone", str(work / "pixel.px"), str(work / "profile-curve.px"), str(out)],
            )
            check_f32(diffs, "base_tone profile", tone.base_tone(pixel, profile), read_px(out))

        def case_fit() -> None:
            x = np.concatenate(
                [
                    np.full(50, 0.02, dtype=np.float32),
                    np.full(10, 0.5, dtype=np.float32),
                    np.linspace(0.0, 0.05, 45, dtype=np.float32),
                ]
            )
            y = np.clip(x * np.float32(0.85) + np.float32(0.01), 0.0, 1.0).astype(np.float32)
            write_px(work / "fit-x.px", x.reshape(-1, 1))
            write_px(work / "fit-y.px", y.reshape(-1, 1))
            out = work / "fit.px"
            run_probe(args.probe, ["edit-measure-tone", "fit", str(work / "fit-x.px"), str(work / "fit-y.px"), str(out)])
            curve = measure.fit(x, y)
            check_f64(diffs, "fit", curve, read_px(out))
            text = run_probe(
                args.probe,
                ["edit-measure-tone", "residual", str(work / "fit-x.px"), str(work / "fit-y.px"), str(out)],
            ).strip()
            phone = struct.unpack("<d", bytes.fromhex(text))[0]
            check_f64(diffs, "residual", measure._residual(x, y, curve), phone)

        def case_json() -> None:
            points = np.array([[0.0, 0.0], [1.9e-05, 1.2e-05], [1.0, 1.0]], dtype=np.float64)
            note = "measured from a.CR3, b.CR3"
            expected = json.dumps({"version": 1, "note": note, "points": np.round(points, 6).tolist()})
            write_px(work / "save-points.px", points)
            got = run_probe(args.probe, ["edit-measure-tone", "dumps", str(work / "save-points.px"), note])
            if got != expected:
                diffs.append("save_base_curve json: text differs from json.dumps")
            points32 = np.array([[0.0, 0.0], [0.123456789, 0.987654321], [1.0, 1.0]], dtype=np.float32)
            expected32 = json.dumps({"version": 1, "note": "", "points": np.round(points32, 6).tolist()})
            write_px(work / "save-f32.px", points32)
            got32 = run_probe(args.probe, ["edit-measure-tone", "dumps", str(work / "save-f32.px"), ""])
            if got32 != expected32:
                diffs.append("save_base_curve json float32: text differs from json.dumps")

        def case_store() -> None:
            phone_path = Path(run_probe(args.probe, ["edit-measure-tone", "store-path"]).strip())
            desk = str(tone.curve_store_path())
            if str(phone_path) != desk:
                diffs.append(f"curve_store_path: {str(phone_path)!r} != {desk!r}")
            points = np.array([[0.0, 0.0], [0.25, 0.2], [1.0, 1.0]], dtype=np.float64)
            note = "roundtrip"
            write_px(work / "round.px", points)
            tone.save_base_curve(points, note)
            before = Path(desk).read_bytes()
            tone.forget_base_curve()
            out = work / "reloaded.px"
            run_probe(
                args.probe,
                ["edit-measure-tone", "save-roundtrip", str(work / "round.px"), note, str(out)],
            )
            after = phone_path.read_bytes()
            if after != before:
                diffs.append("save_base_curve file bytes differ from Python json.dumps")
            loaded = np.asarray(json.loads(after.decode("utf-8"))["points"], dtype=np.float64)
            check_f64(diffs, "base_curve reload", loaded, read_px(out))

        def case_lightroom() -> None:
            image = Image.new("RGB", (8, 6), (10, 20, 30))
            image.putpixel((1, 2), (255, 128, 0))
            image.putpixel((7, 5), (0, 0, 1))
            path = work / "export.jpg"
            image.save(path, quality=95)
            out = work / "lr.px"
            run_probe(args.probe, ["edit-measure-tone", "lightroom", str(path), "4", "3", str(out)])
            check_f32(diffs, "lightroom resize", measure._lightroom(path, (4, 3)), read_px(out))
            out_same = work / "lr-same.px"
            run_probe(args.probe, ["edit-measure-tone", "lightroom", str(path), "8", "6", str(out_same)])
            check_f32(diffs, "lightroom same size", measure._lightroom(path, (8, 6)), read_px(out_same))

        def case_samples() -> None:
            if args.raw is None or args.export is None:
                return
            try:
                desk_x, desk_y = measure.samples(args.raw, args.export)
            except SystemExit as exc:
                diffs.append(f"samples desktop: {exc}")
                return
            x_path = work / "samples-x.px"
            y_path = work / "samples-y.px"
            run_probe(
                args.probe,
                ["edit-measure-tone", "samples", str(args.raw), str(args.export), str(x_path), str(y_path)],
            )
            check_f32(diffs, "samples x", desk_x.reshape(-1, 1), read_px(x_path))
            check_f32(diffs, "samples y", desk_y.reshape(-1, 1), read_px(y_path))

        attempt(diffs, "approximate", case_approx)
        attempt(diffs, "curve_table", case_tables)
        attempt(diffs, "exposure_gain", case_exposure)
        attempt(diffs, "apply/point/base", case_apply_point_base)
        attempt(diffs, "fit", case_fit)
        attempt(diffs, "json", case_json)
        attempt(diffs, "store", case_store)
        attempt(diffs, "lightroom", case_lightroom)
        attempt(diffs, "samples", case_samples)
    return print_total(diffs)


if __name__ == "__main__":
    raise SystemExit(main())
