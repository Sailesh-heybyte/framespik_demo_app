"""Desktop vs probe: natural render and the clip/lift second render.

The check block is not a function in auto_settings.py. This script execs
lines 2017-2053 of that file, so the desktop side is the source itself.
"""

from __future__ import annotations

import json
import struct
import sys
import tempfile
import textwrap
from pathlib import Path

import numpy as np
from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parent))

from edit_compare_common import (  # noqa: E402
    check_f64,
    check_pixels,
    make_parser,
    not_run,
    print_total,
    read_px,
    require_probe,
    run_probe,
    same_f32,
    setup_desktop,
    write_px,
)


def unpack_f64(text: str) -> float:
    return struct.unpack("<d", bytes.fromhex(text))[0]


def parse_numbers(text: str) -> dict:
    """`label none` or `label N` plus N `key hex` lines. Hex is little-endian float64."""
    lines = [line for line in text.splitlines() if line != ""]
    sections = {}
    index = 0
    while index < len(lines):
        label, kind = lines[index].split(" ", 1)
        index += 1
        if kind == "none":
            sections[label] = None
            continue
        count = int(kind)
        order = []
        values = {}
        for _ in range(count):
            key, hex_text = lines[index].split(" ", 1)
            order.append(key)
            values[key] = unpack_f64(hex_text)
            index += 1
        sections[label] = (order, values)
    return sections


def check_map(diffs: list[str], name: str, desk, phone) -> None:
    if desk is None and phone is None:
        return
    if desk is None or phone is None:
        diffs.append(f"{name}: {desk!r} != {phone!r}")
        return
    order, values = phone
    if list(desk.keys()) != order:
        diffs.append(f"{name}: key order {list(desk.keys())} != {order}")
    for key, expected in desk.items():
        if key not in values:
            diffs.append(f"{name}.{key}: missing on the phone")
            continue
        got = values[key]
        if isinstance(expected, bool) or isinstance(got, bool):
            if expected != got:
                diffs.append(f"{name}.{key}: {expected!r} != {got!r}")
            continue
        if isinstance(expected, int):
            if got != expected:
                diffs.append(f"{name}.{key}: {expected} != {got}")
            continue
        check_f64(diffs, f"{name}.{key}", expected, got)
    for key in values:
        if key not in desk:
            diffs.append(f"{name}.{key}: extra on the phone")


def recover_u8(array: np.ndarray) -> np.ndarray:
    scaled = np.rint(np.asarray(array, dtype=np.float64) * 255.0)
    return np.clip(scaled, 0, 255).astype(np.uint8)


def check_image(diffs: list[str], name: str, desk, phone) -> None:
    desk = np.ascontiguousarray(desk, dtype=np.float32)
    phone = np.ascontiguousarray(phone, dtype=np.float32)
    if desk.shape != phone.shape or desk.dtype != phone.dtype:
        diffs.append(f"{name}: shape {desk.shape} {desk.dtype} != {phone.shape} {phone.dtype}, op: apply_grade")
        return
    if same_f32(desk, phone):
        return
    left, right = recover_u8(desk), recover_u8(phone)
    if np.array_equal(left, right):
        diffs.append(f"{name}: float32 bits differ and the uint8 picture matches, op: float32 divide by 255")
        return
    check_pixels(diffs, name, left, right, "apply_grade uint8 then float32/255")


def desktop_block(auto_settings):
    """The source lines, not a second copy of the arithmetic."""
    source = Path(auto_settings.__file__).read_text(encoding="utf-8")
    rows = source.splitlines()[2016:2053]
    if not rows or not rows[0].lstrip().startswith("before =") or "shown = retried" not in rows[-1]:
        raise RuntimeError("auto_settings.py:2017-2053 moved; compare_auto_render_check.py slice is stale")
    code = textwrap.dedent("\n".join(rows))

    def run(work, values, hsl, parametric, intent):
        space = {
            "__builtins__": __builtins__,
            "np": np,
            "work": work,
            "values": values,
            "hsl": hsl,
            "parametric": parametric,
            "intent": intent,
            "_render_natural": auto_settings._render_natural,
            "_detail_lost": auto_settings._detail_lost,
            "_mean_l": auto_settings._mean_l,
            "_even_parametric": auto_settings._even_parametric,
        }
        exec(code, space)
        return space["shown"], space["values"], space["parametric"], work.develop

    return run


def main() -> int:
    parser = make_parser("Compare auto_render_check with desktop auto_settings.py:2015-2053.")
    args = parser.parse_args()
    missing = require_probe(args.probe)
    if missing is not None:
        return missing
    try:
        setup_desktop(args.desktop)
        from photoCulling.services.cullGrade.editing import auto_settings
    except Exception as exc:
        return not_run(f"desktop import failed: {exc}")

    diffs: list[str] = []
    tmp = tempfile.TemporaryDirectory(prefix="fpk-auto-render-")
    root = Path(tmp.name)

    def fail(name: str, exc: BaseException) -> None:
        diffs.append(f"{name}: {exc}")

    def probe(name: str, probe_args: list[str]) -> str | None:
        try:
            return run_probe(args.probe, ["edit-auto_render_check", *probe_args])
        except Exception as exc:
            fail(name, exc)
            return None

    def dump_json(path: Path, value) -> None:
        path.write_text(json.dumps(value), encoding="utf-8")

    def dump_px(path: Path, array: np.ndarray) -> None:
        write_px(path, np.ascontiguousarray(array))

    try:
        block = desktop_block(auto_settings)
        constant = np.full((4, 4, 3), np.float32(0.5), dtype=np.float32)
        ramp = np.linspace(0.0, 1.0, 16 * 16 * 3, dtype=np.float32).reshape(16, 16, 3)
        for name, rgb in (("mean-constant", constant), ("mean-ramp", ramp)):
            path = root / f"{name}.px"
            dump_px(path, rgb)
            out = probe(name, ["mean-l", str(path)])
            if out is None:
                continue
            check_f64(diffs, name, float(auto_settings._mean_l(rgb)), unpack_f64(out.strip()))

        same = np.full((4, 2, 3), np.float32(0.4), dtype=np.float32)
        changed = same.copy()
        changed[0, 0] = np.float32(1.0)
        changed[1, 0] = np.float32(0.0)
        for name, before, after in (("detail-same", same, same), ("detail-ends", same, changed)):
            before_path = root / f"{name}-before.px"
            after_path = root / f"{name}-after.px"
            dump_px(before_path, before)
            dump_px(after_path, after)
            out = probe(name, ["detail-lost", str(before_path), str(after_path)])
            if out is None:
                continue
            blown_hex, crushed_hex = out.split()
            desk_blown, desk_crushed = auto_settings._detail_lost(before, after)
            check_f64(diffs, f"{name}.blown", desk_blown, unpack_f64(blown_hex))
            check_f64(diffs, f"{name}.crushed", desk_crushed, unpack_f64(crushed_hex))

        even_cases = [
            ("even-none", None),
            ("even-empty", {}),
            ("even-floor", {"lights": 10, "darks": -20}),
            ("even-hold", {"lights": 0, "darks": -3}),
            ("even-trunc", json.loads('{"lights": 10.9, "darks": -30}')),
            ("even-missing-lights", {"darks": -5}),
        ]
        for name, parametric in even_cases:
            path = root / f"{name}.json"
            raw = "null" if parametric is None else json.dumps(parametric)
            if name == "even-trunc":
                raw = '{"lights": 10.9, "darks": -30}'
            path.write_text(raw, encoding="utf-8")
            desk_in = None if parametric is None else json.loads(raw)
            desk = auto_settings._even_parametric(desk_in)
            out = probe(name, ["even", str(path)])
            if out is None:
                continue
            parsed = parse_numbers(out)["parametric"]
            check_map(diffs, name, desk, parsed)

        def run_render(name: str, pixels, values, hsl, parametric, bias, develop) -> None:
            image_path = root / f"{name}-image.px"
            dump_px(image_path, pixels)
            values_path = root / f"{name}-values.json"
            hsl_path = root / f"{name}-hsl.json"
            para_path = root / f"{name}-parametric.json"
            bias_path = root / f"{name}-bias.json"
            develop_path = root / f"{name}-develop.txt"
            out_path = root / f"{name}-out.px"
            dump_json(values_path, values)
            dump_json(hsl_path, hsl)
            dump_json(para_path, parametric)
            dump_json(bias_path, bias)
            develop_path.write_bytes(develop.encode("utf-8"))
            image = Image.fromarray(np.ascontiguousarray(pixels), "RGB")
            work = auto_settings.WorkCopy(
                image=image, face_mask=None, bias=dict(bias), develop=develop
            )
            shown = auto_settings._render_natural(work, dict(values), dict(hsl), None if parametric is None else dict(parametric))
            if work.develop != develop:
                diffs.append(f"{name}: develop not restored ({work.develop!r})")
            out = probe(
                name,
                [
                    "render",
                    str(image_path),
                    str(values_path),
                    str(hsl_path),
                    str(para_path),
                    str(bias_path),
                    str(develop_path),
                    str(out_path),
                ],
            )
            if out is None:
                return
            check_image(diffs, name, shown, read_px(out_path))

        grey = np.full((16, 16, 3), 128, np.uint8)
        run_render(
            "render-parametric",
            grey,
            {"exposure": 10, "contrast": 4},
            {"orange": {"hue": 2, "saturation": -4, "luminance": 1}},
            {"lights": 5, "darks": -2, "highlights": -8},
            {"warmth": 1},
            "base=color",
        )

        def run_panel(name: str, pixels, panel, bias, develop) -> None:
            image_path = root / f"{name}-image.px"
            panel_path = root / f"{name}-panel.json"
            bias_path = root / f"{name}-bias.json"
            develop_path = root / f"{name}-develop.txt"
            out_path = root / f"{name}-out.px"
            dump_px(image_path, pixels)
            dump_json(panel_path, panel)
            dump_json(bias_path, bias)
            develop_path.write_bytes(develop.encode("utf-8"))
            image = Image.fromarray(np.ascontiguousarray(pixels), "RGB")
            work = auto_settings.WorkCopy(image=image, face_mask=None, bias=dict(bias), develop=develop)
            shown = auto_settings._panel_rgb(work, dict(panel))
            out = probe(name, ["panel", str(image_path), str(panel_path), str(bias_path), str(develop_path), str(out_path)])
            if out is None:
                return
            check_image(diffs, name, shown, read_px(out_path))

        run_panel("panel-exposure", grey, {"exposure": 12, "contrast": 8, "strength": 100}, {}, "")

        checks = [
            ("check-mid", np.full((16, 16, 3), 128, np.uint8), {"exposure": 0, "contrast": 5}, {}, None, "normal", {"contrast": 2}, ""),
            ("check-dark", np.full((16, 16, 3), 20, np.uint8), {"exposure": -10, "highlights": 0}, {}, None, "normal", {}, ""),
            ("check-dark-low", np.full((16, 16, 3), 20, np.uint8), {"exposure": -20}, {}, None, "low", {}, ""),
            ("check-round", np.full((16, 16, 3), 20, np.uint8), {"exposure": 0.25, "highlights": 0}, {}, None, "normal", {}, ""),
            (
                "check-crushed",
                np.full((16, 16, 3), 12, np.uint8),
                {"exposure": 0, "contrast": 10, "blacks": -20},
                {},
                None,
                "normal",
                {},
                "",
            ),
            (
                "check-blown",
                np.full((16, 16, 3), 200, np.uint8),
                {"exposure": 80, "whites": 40, "highlights": 30},
                {},
                {"lights": 20, "highlights": -25, "darks": -2},
                "normal",
                {},
                "",
            ),
            (
                "check-partial",
                _partial_pixels(),
                {"exposure": 50, "whites": 50, "highlights": 0},
                {"orange": {"hue": 2, "saturation": -4, "luminance": 1}},
                {"shadows": 0, "darks": -12, "lights": 6, "highlights": -5},
                "high",
                {},
                "base=color",
            ),
        ]
        for name, pixels, values, hsl, parametric, intent, bias, develop in checks:
            image_path = root / f"{name}-image.px"
            values_path = root / f"{name}-values.json"
            hsl_path = root / f"{name}-hsl.json"
            para_path = root / f"{name}-parametric.json"
            bias_path = root / f"{name}-bias.json"
            develop_path = root / f"{name}-develop.txt"
            prefix = root / name
            dump_px(image_path, pixels)
            dump_json(values_path, values)
            dump_json(hsl_path, hsl)
            dump_json(para_path, parametric)
            dump_json(bias_path, bias)
            develop_path.write_bytes(develop.encode("utf-8"))
            image = Image.fromarray(np.ascontiguousarray(pixels), "RGB")
            work = auto_settings.WorkCopy(image=image, face_mask=None, bias=dict(bias), develop=develop)
            try:
                shown, desk_values, desk_parametric, desk_develop = block(
                    work, dict(values), dict(hsl), None if parametric is None else dict(parametric), intent
                )
            except Exception as exc:
                fail(name, exc)
                continue
            out = probe(
                name,
                [
                    "check",
                    str(image_path),
                    str(values_path),
                    str(hsl_path),
                    str(para_path),
                    intent,
                    str(bias_path),
                    str(develop_path),
                    str(prefix),
                ],
            )
            if out is None:
                continue
            check_image(diffs, f"{name}.shown", shown, read_px(Path(str(prefix) + ".px")))
            if Path(str(prefix) + ".develop").read_bytes() != desk_develop.encode("utf-8"):
                diffs.append(f"{name}: develop {desk_develop!r} was not restored")
            sections = parse_numbers(Path(str(prefix) + ".txt").read_text(encoding="utf-8"))
            check_map(diffs, f"{name}.values", desk_values, sections["values"])
            check_map(diffs, f"{name}.parametric", desk_parametric, sections["parametric"])
    except Exception as exc:
        diffs.append(f"compare aborted: {exc}")
    finally:
        tmp.cleanup()

    return print_total(diffs)


def _partial_pixels() -> np.ndarray:
    pixels = np.zeros((32, 32, 3), np.uint8)
    pixels[:] = (30, 40, 50)
    pixels[0:8, 0:8] = 230
    return pixels


if __name__ == "__main__":
    sys.exit(main())
