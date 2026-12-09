"""Desktop local_ops helpers owned by local_misc against the edit-local-misc probe.

Float32 pictures that are not bit-identical are compared as 8-bit pixels
(np.rint of float32 * 255). Float64 results use relative 1e-12. photo_key and
full-grain strength are the widened or interp float, compared as hex. The
script prints TOTAL differences: N.

  python engine-tests/compare_local_misc.py --desktop <django> --probe <fpk_probe>
"""

from __future__ import annotations

import json
import struct
import sys
import tempfile
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent))

from edit_compare_common import (  # noqa: E402
    check_f32,
    check_f64,
    check_pixels,
    float64_bits,
    make_parser,
    print_total,
    read_px,
    require_probe,
    run_probe,
    same_f32,
    setup_desktop,
    write_px,
)


def to_u8(image: np.ndarray) -> np.ndarray:
    x = np.asarray(image, dtype=np.float32)
    y = np.rint(x * np.float32(255.0))
    return np.clip(y, 0, 255).astype(np.uint8)


def picture(diffs, name, desk, phone, op, exact=False):
    if phone.shape != desk.shape or phone.dtype != desk.dtype:
        diffs.append(f"{name}: probe {phone.shape} {phone.dtype} != desktop {desk.shape} {desk.dtype}, op: {op}")
        return
    if desk.dtype == np.float64:
        check_f64(diffs, name, desk, phone)
        return
    if exact or same_f32(desk, phone):
        if exact:
            check_f32(diffs, name, desk, phone)
        return
    check_pixels(diffs, name, to_u8(desk), to_u8(phone), op)


def run_image(diffs, probe, args, desk, out: Path, name, op, exact=False):
    run_probe(probe, args)
    picture(diffs, name, desk, read_px(out), op, exact)


def hex_list(values) -> str:
    return "".join(struct.pack("<d", float(v)).hex() for v in values)


def report(book) -> str:
    lines = []
    for name, op in book.items():
        for key, value in op.items():
            nested = isinstance(value, list) and value and isinstance(value[0], list)
            if nested:
                body = f"c\t{len(value)}"
                for curve in value:
                    body += f":{len(curve)}:" + hex_list(curve)
                field = body
            elif isinstance(value, list):
                field = "l\t" + hex_list(value)
            else:
                field = "n\t" + struct.pack("<d", float(value)).hex()
            lines.append(f"{name}\t{key}\t{field}")
    return ("\n".join(lines) + "\n") if lines else ""


def bind(local_ops, path: Path):
    local_ops.TUNING_FILE = Path(path)
    local_ops.forget()


def rgb_image(h, w, seed):
    rng = np.random.default_rng(seed)
    return np.ascontiguousarray(rng.random((h, w, 3), dtype=np.float32) * np.float32(0.9) + np.float32(0.04))


def plane(h, w, seed):
    rng = np.random.default_rng(seed)
    return np.ascontiguousarray(rng.random((h, w), dtype=np.float32))


def main() -> int:
    args = make_parser("compare local_misc with desktop local_ops").parse_args()
    missing = require_probe(args.probe)
    if missing is not None:
        return missing
    setup_desktop(args.desktop)
    from photoCulling.services.cullGrade.editing import local_ops

    diffs: list[str] = []
    tuning = Path(local_ops.__file__).resolve().parents[3] / "data" / "local_tuning.json"
    original = local_ops.TUNING_FILE
    try:
        with tempfile.TemporaryDirectory(prefix="fpk-local-misc-") as folder_name:
            folder = Path(folder_name)
            missing_file = folder / "no-such-tuning.json"
            image = rgb_image(12, 17, 21)
            src = folder / "rgb.px"
            write_px(src, image)
            field = plane(15, 16, 22)
            field_px = folder / "field.px"
            write_px(field_px, field)

            bind(local_ops, tuning)
            desk_report = report(local_ops.tuning())
            phone_report = run_probe(args.probe, ["edit-local-misc", "tuning", str(tuning)])
            if phone_report != desk_report:
                diffs.append("tuning file: report text differs")
            bind(local_ops, missing_file)
            desk_default = report(local_ops.tuning())
            phone_default = run_probe(args.probe, ["edit-local-misc", "tuning", str(missing_file)])
            if phone_default != desk_default:
                diffs.append("tuning defaults: report text differs")
            switched = run_probe(args.probe, ["edit-local-misc", "tuning-switch", str(tuning), str(missing_file)])
            left, sep, right = switched.partition("---\n")
            if sep != "---\n" or left != desk_report or right != desk_default:
                diffs.append("tuning-switch: forget did not reload the second file")

            for fraction, h, w, label in ((0.08, 12, 17, "pixels-08"), (0.5, 5, 5, "pixels-half"), (0.1, 1, 1, "pixels-min")):
                shape = np.zeros((h, w, 3), np.float32)
                desk = local_ops._pixels(fraction, shape)
                phone = int(run_probe(args.probe, ["edit-local-misc", "pixels", float64_bits(fraction), str(h), str(w)]).strip())
                if phone != desk:
                    diffs.append(f"{label}: {phone} != {desk}")

            luma = np.linspace(0.01, 0.8, 3 * 520, dtype=np.float32).reshape(3, 520)
            luma_px = folder / "luma.px"
            write_px(luma_px, luma)
            desk_key = float(local_ops.photo_key(luma))
            phone_key = run_probe(args.probe, ["edit-local-misc", "photo-key", str(luma_px)]).strip()
            if phone_key != float64_bits(desk_key):
                diffs.append(f"photo-key: {phone_key} != {float64_bits(desk_key)}")

            wide = image.astype(np.float64)
            wide_px = folder / "wide.px"
            write_px(wide_px, wide)
            for space, src_px, src_image, label in (
                ("srgb", src, image, "luma-f32"),
                ("prophoto", wide_px, wide, "luma-f64"),
            ):
                out = folder / f"{label}.px"
                desk = local_ops._luma(src_image, space)
                run_image(diffs, args.probe, ["edit-local-misc", "luma", str(src_px), str(out), space], desk, out, label,
                          "ws.luma", exact=True)

            out = folder / "box.px"
            run_image(diffs, args.probe, ["edit-local-misc", "box", str(field_px), str(out), "5"], local_ops._box(field, 5), out,
                      "box", "cv2.blur")
            out = folder / "gaussian.px"
            run_image(diffs, args.probe, ["edit-local-misc", "gaussian", str(field_px), str(out), float64_bits(1.25)],
                      local_ops._gaussian(field, 1.25), out, "gaussian", "cv2.GaussianBlur")

            knots = np.linspace(0.0, 1.0, 5)
            values = np.array([0.0, 0.2, 0.15, 0.8, 1.0])
            knot_hex = hex_list(knots)
            value_hex = hex_list(values)
            out = folder / "interp.px"
            run_image(diffs, args.probe, ["edit-local-misc", "interp", str(field_px), str(out), knot_hex, value_hex],
                      local_ops._interp(field, knots, values), out, "interp", "np.interp astype float32", exact=True)
            out = folder / "np-interp.px"
            run_image(diffs, args.probe, ["edit-local-misc", "np-interp", str(field_px), str(out), knot_hex, value_hex],
                      np.interp(field, knots, values), out, "np-interp", "np.interp")

            guide = field
            source = np.ascontiguousarray(np.sqrt(field))
            source_px = folder / "source.px"
            write_px(source_px, source)
            out = folder / "guided.px"
            run_image(diffs, args.probe, ["edit-local-misc", "guided", str(field_px), str(source_px), str(out), "2", float64_bits(0.01)],
                      local_ops.guided(guide, source, 2, 0.01), out, "guided", "guided filter cv2.blur")
            out = folder / "smooth.px"
            run_image(diffs, args.probe, ["edit-local-misc", "smooth-base", str(field_px), str(out), float64_bits(0.2), float64_bits(0.01)],
                      local_ops._smooth_base(field, 0.2, 0.01), out, "smooth-base", "guided filter cv2.blur")
            out = folder / "smoothstep.px"
            run_image(diffs, args.probe, ["edit-local-misc", "smoothstep", str(field_px), str(out), float64_bits(0.2), float64_bits(0.7)],
                      local_ops._smoothstep(0.2, 0.7, field), out, "smoothstep", "_smoothstep", exact=True)

            out = folder / "sat1.px"
            run_image(diffs, args.probe, ["edit-local-misc", "sat-scalar", str(src), str(out), float64_bits(1.0), "srgb"],
                      local_ops._with_saturation(image, 1.0, "srgb"), out, "sat-1", "_with_saturation", exact=True)
            out = folder / "sat12.px"
            run_image(diffs, args.probe, ["edit-local-misc", "sat-scalar", str(src), str(out), float64_bits(1.2), "prophoto"],
                      local_ops._with_saturation(image, 1.2, "prophoto"), out, "sat-1.2", "_with_saturation", exact=True)
            factor = np.linspace(0.4, 1.6, image.shape[0] * image.shape[1], dtype=np.float32).reshape(image.shape[:2])
            factor_px = folder / "factor.px"
            write_px(factor_px, factor)
            out = folder / "satmap.px"
            run_image(diffs, args.probe, ["edit-local-misc", "sat-map", str(src), str(factor_px), str(out), "srgb"],
                      local_ops._with_saturation(image, factor, "srgb"), out, "sat-map", "_with_saturation", exact=True)

            bind(local_ops, tuning)
            cases = (
                ("highlights", 0.0, "srgb", True),
                ("highlights", 0.45, "srgb", False),
                ("highlights", -0.35, "prophoto", False),
                ("shadows", 0.5, "srgb", False),
                ("shadows", -0.4, "srgb", False),
            )
            for name, amount, space, exact in cases:
                out = folder / f"{name}-{amount}-{space}.px"
                fn = local_ops.highlights if name == "highlights" else local_ops.shadows
                desk = fn(image, amount, None, space)
                run_image(diffs, args.probe,
                          ["edit-local-misc", name, str(src), str(out), float64_bits(amount), space, str(tuning)],
                          desk, out, f"{name}-{amount}-{space}", f"local_ops.{name}", exact)
            out = folder / "regions.px"
            run_image(diffs, args.probe,
                      ["edit-local-misc", "regions", str(src), str(out), float64_bits(0.4), float64_bits(-0.3), "srgb", str(tuning)],
                      local_ops.regions(image, 0.4, -0.3, "srgb"), out, "regions", "local_ops.regions")

            tone = {
                "radius": 0.0268,
                "eps": 0.0146,
                "saturation": 0.023,
                "fine_radius": 0.001,
                "fine_keep": 0.6,
                "key_ref": 0.4,
                "key_power": 0.0,
                "hold": 0.0,
                "band_detail": [[0.0, 0.2, 0.4, 0.6, 0.8, 1.0], [1.0, 0.8, 0.4, 0.2, 0.1, 0.0]],
                "shift": [0.0, 0.15, 0.12, 0.09, 0.06, 0.04, 0.02, 0.009, 0.002, 0.0001, 0.0],
                "detail": [0.0] * 11,
            }
            tone_path = folder / "tone.json"
            tone_path.write_text(json.dumps(tone), encoding="utf-8", newline="\n")
            out = folder / "region-tone.px"
            run_image(diffs, args.probe,
                      ["edit-local-misc", "region-tone", str(src), str(out), float64_bits(0.5), "srgb", str(tone_path)],
                      local_ops._region_tone(image, 0.5, tone, "srgb"), out, "region-tone", "local_ops._region_tone")
            held = dict(tone)
            held["key_power"] = -0.5
            held["hold"] = 0.4
            held["band_detail"] = []
            held["fine_keep"] = 0.0
            held_path = folder / "held.json"
            held_path.write_text(json.dumps(held), encoding="utf-8", newline="\n")
            out = folder / "region-held.px"
            run_image(diffs, args.probe,
                      ["edit-local-misc", "region-tone", str(src), str(out), float64_bits(-0.35), "prophoto", str(held_path)],
                      local_ops._region_tone(image, -0.35, held, "prophoto"), out, "region-held", "local_ops._region_tone")

            mask_out = folder / "mask.px"
            desk_mask = local_ops.vignette_mask(image.shape[:2], 0.4, 0.6, 0.2, None, None)
            run_image(diffs, args.probe,
                      ["edit-local-misc", "vignette-mask", str(mask_out), "12", "17", float64_bits(0.4), float64_bits(0.6),
                       float64_bits(0.2), str(tuning), "-"],
                      desk_mask, mask_out, "vignette-mask", "vignette_mask")
            box_mask = local_ops.vignette_mask((12, 17), 0.5, -0.5, 0.8, (1, 2, 16, 11), None)
            box_out = folder / "mask-box.px"
            run_image(diffs, args.probe,
                      ["edit-local-misc", "vignette-mask", str(box_out), "12", "17", float64_bits(0.5), float64_bits(-0.5),
                       float64_bits(0.8), str(tuning), "1", "2", "16", "11"],
                      box_mask, box_out, "vignette-mask-crop", "vignette_mask")
            bright = np.clip(local_ops._luma(local_ops.ws.decode(image, local_ops.ws.SRGB), local_ops.ws.SRGB), 0.0, 1.0)
            bright_px = folder / "bright.px"
            write_px(bright_px, np.ascontiguousarray(bright, dtype=np.float32))
            mask_in = folder / "mask-in.px"
            write_px(mask_in, np.ascontiguousarray(desk_mask, dtype=np.float64))
            factor_out = folder / "vfactor.px"
            desk_factor = local_ops.vignette_factor(desk_mask, bright, -0.5, 0.4, None)
            run_image(diffs, args.probe,
                      ["edit-local-misc", "vignette-factor", str(mask_in), str(bright_px), str(factor_out), float64_bits(-0.5),
                       float64_bits(0.4), str(tuning)],
                      desk_factor, factor_out, "vignette-factor", "vignette_factor")
            vig = dict(local_ops.tuning()["vignette"])
            vig["saturation"] = 0.2
            vig_path = folder / "vig.json"
            vig_path.write_text(json.dumps(vig), encoding="utf-8", newline="\n")
            for amount, roundness, feather, highlights, frame, params, label in (
                (-0.55, 0.6, 0.2, 0.4, None, None, "vignette-dark"),
                (0.3, -0.4, 0.9, 0.0, (1, 2, 16, 11), None, "vignette-light"),
                (0.0, 0.5, 0.5, 0.0, None, None, "vignette-zero"),
                (-0.4, 0.0, 0.5, 0.0, None, vig, "vignette-sat"),
            ):
                out = folder / f"{label}.px"
                frame_args = ["-"] if frame is None else [str(v) for v in frame]
                params_arg = "-" if params is None else str(vig_path)
                desk = local_ops.vignette(image, amount, 0.45, roundness, feather, highlights, frame, params)
                run_image(diffs, args.probe,
                          ["edit-local-misc", "vignette", str(src), str(out), float64_bits(amount), float64_bits(0.45),
                           float64_bits(roundness), float64_bits(feather), float64_bits(highlights), str(tuning),
                           params_arg, *frame_args],
                          desk, out, label, "local_ops.vignette", exact=(amount == 0.0))

            out = folder / "sharpen.px"
            run_image(diffs, args.probe,
                      ["edit-local-misc", "sharpen", str(src), str(out), float64_bits(40.0), float64_bits(1.2), float64_bits(50.0),
                       float64_bits(30.0), float64_bits(1.0), str(tuning)],
                      local_ops.sharpen(image, 40.0, 1.2, 50.0, 30.0, 1.0, None), out, "sharpen", "local_ops.sharpen cv2.GaussianBlur")
            out = folder / "sharpen0.px"
            run_image(diffs, args.probe,
                      ["edit-local-misc", "sharpen", str(src), str(out), float64_bits(0.0), float64_bits(1.0), float64_bits(0.0),
                       float64_bits(0.0), float64_bits(1.0), str(tuning)],
                      local_ops.sharpen(image, 0.0, 1.0, 0.0, 0.0, 1.0, None), out, "sharpen-0", "local_ops.sharpen", exact=True)
            out = folder / "denoise.px"
            run_image(diffs, args.probe,
                      ["edit-local-misc", "denoise", str(src), str(out), float64_bits(40.0), float64_bits(25.0), float64_bits(1.0), str(tuning)],
                      local_ops.denoise(image, 40.0, 25.0, 1.0, None), out, "denoise", "local_ops.denoise cv2.GaussianBlur guided")
            out = folder / "denoise0.px"
            run_image(diffs, args.probe,
                      ["edit-local-misc", "denoise", str(src), str(out), float64_bits(0.0), float64_bits(0.0), float64_bits(1.0), str(tuning)],
                      local_ops.denoise(image, 0.0, 0.0, 1.0, None), out, "denoise-0", "local_ops.denoise", exact=True)

            seed = 20251
            for lag, label in ((0.0, "mixed-zero"), (0.22, "mixed-lag")):
                out = folder / f"{label}.px"
                rng = np.random.default_rng(seed)
                desk = local_ops._mixed_noise((8, 9), np.float64(lag), rng)
                run_image(diffs, args.probe, ["edit-local-misc", "mixed-noise", str(out), "8", "9", float64_bits(lag), str(seed)],
                          desk, out, label, "mixed_noise cv2.GaussianBlur np.random.default_rng")
            out = folder / "particle.px"
            rng = np.random.default_rng(seed)
            desk = local_ops.particle_noise((8, 9), 1.1, 0.4, rng)
            run_image(diffs, args.probe,
                      ["edit-local-misc", "particle-noise", str(out), "8", "9", float64_bits(1.1), float64_bits(0.4), str(seed)],
                      desk, out, "particle", "particle_noise cv2.GaussianBlur")
            out = folder / "full.px"
            rng = np.random.default_rng(seed)
            bind(local_ops, tuning)
            desk_noise, desk_strength = local_ops._full_grain((8, 9), 40.0, 30.0, 60.0, local_ops.tuning()["grain"], rng)
            phone_strength = run_probe(args.probe, ["edit-local-misc", "full-grain", str(out), "8", "9", float64_bits(40.0),
                                                    float64_bits(30.0), float64_bits(60.0), str(tuning), str(seed)]).strip()
            picture(diffs, "full-grain", desk_noise, read_px(out), "particle_noise cv2.GaussianBlur")
            if phone_strength != float64_bits(desk_strength):
                diffs.append(f"full-grain strength: {phone_strength} != {float64_bits(desk_strength)}")

            for ratio, soften, label in ((0.2, 0, "grain-mixed"), (0.25, 0, "grain-full"), (0.25, 1, "grain-soft"), (1.0, 0, "grain-same")):
                out = folder / f"{label}.px"
                desk = local_ops.grain(image, 40.0, 30.0, 60.0, ratio, None, bool(soften))
                run_image(diffs, args.probe,
                          ["edit-local-misc", "grain", str(src), str(out), float64_bits(40.0), float64_bits(30.0), float64_bits(60.0),
                           float64_bits(ratio), str(soften), str(tuning)],
                          desk, out, label, "local_ops.grain cv2.GaussianBlur cv2.resize")

            stored = {
                "operators": {
                    "grain": {
                        "ratio": 1,
                        "note": "caf\u00e9 \"quote\"",
                        "empty": [],
                        "nested": {},
                        "flag": True,
                        "off": False,
                        "missing": None,
                        "neg": -0.0,
                        "z": 1.0,
                    }
                },
                "extra": [1, 1.0, False],
            }
            stored_path = folder / "stored.json"
            stored_path.write_text(json.dumps(stored), encoding="utf-8", newline="\n")
            desk_dest = folder / "desk.json"
            phone_dest = folder / "phone.json"
            local_ops.TUNING_FILE = desk_dest
            local_ops.save_tuning(stored)
            run_probe(args.probe, ["edit-local-misc", "save-tuning", str(stored_path), str(phone_dest)])
            if desk_dest.read_bytes() != phone_dest.read_bytes():
                diffs.append("save-tuning: file bytes differ")
    finally:
        local_ops.TUNING_FILE = original
        local_ops.forget()
    return print_total(diffs)


if __name__ == "__main__":
    sys.exit(main())
