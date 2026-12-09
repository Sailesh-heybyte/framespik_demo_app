"""Desktop auto_color.py against the edit-write probe.

The first probe form is ``edit-write <photo> <preset> <out.jpg>``. The other
subcommands compare the pieces that form writes: the plan, the curve table,
``_apply_tone``, ``corrected_preview`` (which is ``_finish``), and
``plan_for_file``. JPEG bytes are not required to match. Decoded pixels use
the pixel rule, and EXIF, ICC, layer, and quantization must match.

``--photos`` runs ``write_corrected`` at strength medium on each image.
``--presets`` runs each ``.xmp``, ``.lrtemplate``, and ``.dng`` through the
same preset rule as the probe, on the synthetic JPEG from this script.
"""

from __future__ import annotations

import json
import struct
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

import numpy as np
from PIL import Image

from edit_compare_common import (
    check_f64,
    check_pixels,
    iter_photos,
    make_parser,
    print_total,
    read_px,
    require_probe,
    run_probe,
    setup_desktop,
    write_px,
)


def plan_values(plan) -> list[float]:
    return [
        float(plan.gains[0]),
        float(plan.gains[1]),
        float(plan.gains[2]),
        float(plan.black),
        float(plan.white),
        float(plan.gamma),
    ]


def parse_f64_line(text: str) -> list[float]:
    line = ""
    for row in text.splitlines():
        if row.strip():
            line = row.strip()
            break
    if len(line) != 96:
        raise RuntimeError(f"plan hex is {len(line)} chars, want 96")
    return [struct.unpack("<d", bytes.fromhex(line[i : i + 16]))[0] for i in range(0, 96, 16)]


def warm() -> np.ndarray:
    ramp = np.linspace(40, 200, 120, dtype=np.float32)
    grid = np.tile(ramp, (90, 1))
    rgb = np.stack([grid * 1.18, grid * 1.0, grid * 0.78], axis=-1)
    return np.clip(rgb, 0, 255).astype(np.uint8)


def gray() -> np.ndarray:
    ramp = np.linspace(8, 247, 256, dtype=np.float32)
    grid = np.tile(ramp, (64, 1))
    return np.stack([grid, grid, grid], axis=-1).astype(np.uint8)


def skin_noise() -> np.ndarray:
    rng = np.random.default_rng(1)
    base = np.zeros((40, 48, 3), dtype=np.int16)
    base[:, :] = (200, 140, 120)
    noisy = np.clip(base + rng.integers(-30, 30, base.shape), 0, 255).astype(np.uint8)
    noisy[:, :, 0] = np.clip(noisy[:, :, 0], 160, 230)
    noisy[:, :, 1] = np.clip(noisy[:, :, 1], 90, 170)
    noisy[:, :, 2] = np.clip(noisy[:, :, 2], 80, 150)
    return noisy


def subject_frame() -> np.ndarray:
    return np.arange(24 * 32 * 3, dtype=np.uint8).reshape(24, 32, 3)


def write_json(path: Path, value) -> None:
    path.write_text(json.dumps(value), encoding="utf-8")


def write_text(path: Path, text: str | None) -> str:
    if text is None:
        return "-"
    path.write_bytes(text.encode("utf-8"))
    return str(path)


def both_failed(diffs: list[str], name: str, desk_err, phone_err) -> bool:
    if desk_err and phone_err:
        return True
    if desk_err:
        diffs.append(f"{name}: desktop {desk_err}")
        return True
    if phone_err:
        diffs.append(f"{name}: probe {phone_err}")
        return True
    return False


def call_probe(probe, args: list[str]):
    try:
        return run_probe(probe, args), None
    except RuntimeError as exc:
        return None, str(exc)


def call_desk(fn):
    try:
        return fn(), None
    except Exception as exc:  # noqa: BLE001 - the desktop exception is the result
        return None, f"{type(exc).__name__}: {exc}"


def check_plan(diffs, name, desk_plan, text: str) -> None:
    try:
        phone = parse_f64_line(text)
    except RuntimeError as exc:
        diffs.append(f"{name}: {exc}")
        return
    check_f64(diffs, name, plan_values(desk_plan), phone)


def check_jpeg(diffs, name, desk_path: Path, phone_path: Path) -> None:
    if not desk_path.is_file() or not phone_path.is_file():
        diffs.append(f"{name}: jpeg missing desk={desk_path.is_file()} phone={phone_path.is_file()}")
        return
    with Image.open(desk_path) as desk, Image.open(phone_path) as phone:
        desk.load()
        phone.load()
        check_pixels(
            diffs,
            f"{name} pixels",
            np.asarray(desk.convert("RGB")),
            np.asarray(phone.convert("RGB")),
            "write_corrected JPEG",
        )
        if desk.info.get("exif") != phone.info.get("exif"):
            diffs.append(f"{name}: EXIF differs")
        if desk.info.get("icc_profile") != phone.info.get("icc_profile"):
            diffs.append(f"{name}: ICC differs")
        if getattr(desk, "layer", None) != getattr(phone, "layer", None):
            diffs.append(f"{name}: JPEG layer differs")
        if getattr(desk, "quantization", None) != getattr(phone, "quantization", None):
            diffs.append(f"{name}: JPEG quantization differs")


def looks_like_file(token: str) -> bool:
    lower = token.lower()
    return "/" in token or "\\" in token or lower.endswith((".xmp", ".json", ".lrtemplate", ".dng"))


def is_strength_word(token: str) -> bool:
    return token.strip().lower() in {"low", "medium", "high"}


def preset_args(token: str, panel_to_engine):
    """The edit-write preset rule. Returns write_corrected's tail arguments."""
    if not looks_like_file(token) and is_strength_word(token):
        return token, None, None, None, None, None
    path = Path(token)
    if looks_like_file(token) and not path.is_file():
        raise FileNotFoundError(token)
    if not path.is_file():
        raise RuntimeError(f"preset is not a strength or a preset file: {token}")
    if path.suffix.lower() == ".json":
        payload = json.loads(path.read_text(encoding="utf-8"))
        if not isinstance(payload, dict):
            raise RuntimeError("preset JSON is not an object")
        if payload.get("autoColor") is True:
            fixes = payload.get("fixes", None)
            if fixes is not None:
                fixes = set(fixes)
            return (
                payload.get("strength"),
                fixes,
                payload.get("portrait"),
                payload.get("grade"),
                payload.get("curve"),
                payload.get("develop"),
            )
        row = any(key in payload for key in ("name", "id", "source")) and isinstance(payload.get("values"), dict)
        edit = payload["values"] if row else payload
        grade, curve, develop = panel_to_engine(edit)
        return "medium", None, None, grade, curve, develop
    raw = path.read_bytes().decode("latin-1")
    from photoCulling.services.cullGrade.editing.edit_presets import (
        parse_lrtemplate,
        parse_xmp_preset,
        preset_from_dng,
    )

    if path.suffix.lower() == ".lrtemplate":
        preset = parse_lrtemplate(raw, path.stem)
    elif path.suffix.lower() == ".dng":
        _name, xmp = preset_from_dng(raw)
        preset = parse_xmp_preset(xmp, path.stem)
    elif path.suffix.lower() == ".xmp":
        preset = parse_xmp_preset(raw, path.stem)
    else:
        raise RuntimeError("preset file is not .xmp, .json, .lrtemplate, or .dng")
    grade, curve, develop = panel_to_engine(preset.values)
    return "medium", None, None, grade, curve, develop


def run_write(diffs, name, probe, source: Path, dest_name: str, token: str, tmp: Path, write_corrected, panel_to_engine):
    original = source.read_bytes()
    desk_path = tmp / f"{name}-desk-{dest_name}"
    phone_path = tmp / f"{name}-phone-{dest_name}"
    desk, desk_err = call_desk(
        lambda: write_corrected(source, desk_path, *preset_args(token, panel_to_engine))
    )
    text, phone_err = call_probe(probe, ["edit-write", str(source), token, str(phone_path)])
    if source.read_bytes() != original:
        diffs.append(f"{name}: source bytes changed")
    if both_failed(diffs, name, desk_err, phone_err):
        return
    check_plan(diffs, f"{name} plan", desk, text)
    check_jpeg(diffs, name, desk_path.with_suffix(".jpg"), phone_path.with_suffix(".jpg"))


def run_plan(diffs, name, probe, rgb, strength, fixes, tmp: Path, plan_for_pixels):
    src = tmp / f"{name}.px"
    fix_path = tmp / f"{name}-fixes.json"
    write_px(src, rgb)
    if fixes is None:
        fix_arg = "-"
    else:
        write_json(fix_path, fixes)
        fix_arg = str(fix_path)
    desk, desk_err = call_desk(lambda: plan_for_pixels(rgb, strength, None if fixes is None else set(fixes)))
    text, phone_err = call_probe(probe, ["edit-write", "plan", str(src), "-" if strength is None else strength, fix_arg])
    if both_failed(diffs, name, desk_err, phone_err):
        return
    check_plan(diffs, name, desk, text)


def main() -> int:
    parser = make_parser("Desktop auto_color.py against the edit-write probe.")
    args = parser.parse_args()
    missing = require_probe(args.probe)
    if missing is not None:
        return missing
    setup_desktop(args.desktop)
    from photoCulling.services.cullGrade.editing.auto_color import (
        _apply_tone,
        corrected_preview,
        curve_table,
        normalize_fixes,
        normalize_strength,
        output_folder_for,
        plan_for_file,
        plan_for_pixels,
        write_corrected,
    )
    from photoCulling.services.cullGrade.editing.panel import panel_to_engine

    diffs: list[str] = []
    probe = args.probe
    with tempfile.TemporaryDirectory() as folder:
        tmp = Path(folder)
        frames = {
            "warm": warm(),
            "gray": gray(),
            "skin": skin_noise(),
            "subject": subject_frame(),
        }
        for name, rgb in frames.items():
            write_px(tmp / f"{name}.px", rgb)

        norm_cases = [
            ("none", None, None),
            ("high", " HIGH ", ["whiteBalance", "nope", "crop"]),
            ("empty", "nope", []),
            ("low", "low", ["exposure", "contrast"]),
        ]
        for name, strength, fixes in norm_cases:
            fix_arg = "-"
            if fixes is not None:
                write_json(tmp / f"norm-{name}.json", fixes)
                fix_arg = str(tmp / f"norm-{name}.json")
            desk_strength, desk_err = call_desk(lambda strength=strength: normalize_strength(strength))
            desk_fixes, fix_err = call_desk(lambda fixes=fixes: normalize_fixes(fixes))
            text, phone_err = call_probe(probe, ["edit-write", "norm", "-" if strength is None else strength, fix_arg])
            err = desk_err or fix_err
            if both_failed(diffs, f"norm {name}", err, phone_err):
                continue
            lines = [line for line in text.splitlines() if line.strip()]
            got_strength = lines[0][len("strength ") :] if lines and lines[0].startswith("strength ") else None
            if len(lines) == 2 and lines[1] == "fixes":
                got_fixes = []
            elif len(lines) == 2 and lines[1].startswith("fixes "):
                got_fixes = lines[1][len("fixes ") :].split()
            else:
                diffs.append(f"norm {name}: probe text {text!r}")
                continue
            if got_strength != desk_strength:
                diffs.append(f"norm {name}: strength {got_strength} != {desk_strength}")
            if got_fixes != sorted(desk_fixes):
                diffs.append(f"norm {name}: fixes {got_fixes} != {sorted(desk_fixes)}")

        for label, path in (
            ("relative", "Shoot"),
            ("absolute", str(tmp / "Album")),
        ):
            text, phone_err = call_probe(probe, ["edit-write", "folder", path])
            desk, desk_err = call_desk(lambda path=path: str(output_folder_for(Path(path))))
            if both_failed(diffs, f"folder {label}", desk_err, phone_err):
                continue
            if text.strip() != desk:
                diffs.append(f"folder {label}: {text.strip()!r} != {desk!r}")

        run_plan(diffs, "warm-high", probe, frames["warm"], "high", None, tmp, plan_for_pixels)
        run_plan(diffs, "warm-low", probe, frames["warm"], "low", None, tmp, plan_for_pixels)
        run_plan(diffs, "warm-medium", probe, frames["warm"], None, None, tmp, plan_for_pixels)
        run_plan(diffs, "wb-off", probe, frames["warm"], "high", ["exposure", "contrast"], tmp, plan_for_pixels)
        run_plan(diffs, "no-fixes", probe, frames["warm"], "medium", [], tmp, plan_for_pixels)
        run_plan(diffs, "gray-high", probe, frames["gray"], "high", None, tmp, plan_for_pixels)

        desk, desk_err = call_desk(lambda: curve_table(plan_for_pixels(frames["warm"], "medium")))
        text, phone_err = call_probe(
            probe,
            ["edit-write", "table", str(tmp / "warm.px"), "medium", "-", str(tmp / "table.bin")],
        )
        if not both_failed(diffs, "curve table", desk_err, phone_err):
            raw = (tmp / "table.bin").read_bytes()
            want = bytes(int(value) & 0xFF for value in desk)
            if raw != want:
                n = sum(a != b for a, b in zip(raw, want)) + abs(len(raw) - len(want))
                diffs.append(f"curve table: {n} bytes differ")

        desk, desk_err = call_desk(lambda: plan_for_pixels(frames["warm"], "high").to_json())
        text, phone_err = call_probe(probe, ["edit-write", "json", str(tmp / "warm.px"), "high", "-"])
        if not both_failed(diffs, "to_json", desk_err, phone_err):
            if text.strip() != json.dumps(desk):
                diffs.append(f"to_json: {text.strip()!r} != {json.dumps(desk)!r}")

        tone_cases = [
            ("highlights", frames["warm"], "medium", ["highlights"]),
            ("shadows", frames["warm"], "high", ["shadows"]),
            ("subject", frames["subject"], "high", ["subject"]),
            ("skin", frames["skin"], "high", ["skin"]),
            ("crop", np.zeros((50, 80, 3), dtype=np.uint8), "low", ["crop"]),
            ("all-tone", frames["skin"], "high", ["highlights", "shadows", "subject", "skin", "crop"]),
        ]
        for name, rgb, strength, fixes in tone_cases:
            src = tmp / f"tone-{name}.px"
            write_px(src, rgb)
            write_json(tmp / f"tone-{name}.json", fixes)
            desk, desk_err = call_desk(
                lambda rgb=rgb, strength=strength, fixes=fixes: np.asarray(
                    _apply_tone(Image.fromarray(rgb, "RGB"), strength, set(fixes))
                )
            )
            _text, phone_err = call_probe(
                probe,
                [
                    "edit-write",
                    "tone",
                    str(src),
                    str(tmp / f"tone-{name}-out.px"),
                    strength,
                    str(tmp / f"tone-{name}.json"),
                ],
            )
            if both_failed(diffs, f"tone {name}", desk_err, phone_err):
                continue
            check_pixels(diffs, f"tone {name}", desk, read_px(tmp / f"tone-{name}-out.px"), name)

        source = tmp / "IMG_0001.jpg"
        Image.fromarray(frames["warm"], "RGB").save(source, format="JPEG", quality=92)
        png = tmp / "flat.png"
        Image.fromarray(frames["skin"], "RGB").save(png)
        exif_path = tmp / "turned.jpg"
        turned = Image.fromarray(frames["warm"], "RGB")
        exif = Image.Exif()
        exif[274] = 6
        turned.save(exif_path, format="JPEG", quality=92, exif=exif.tobytes())

        desk, desk_err = call_desk(lambda: plan_for_file(source, "high", {"exposure", "contrast"}))
        write_json(tmp / "file-fixes.json", ["exposure", "contrast"])
        text, phone_err = call_probe(probe, ["edit-write", "file", str(source), "high", str(tmp / "file-fixes.json")])
        if not both_failed(diffs, "plan_for_file", desk_err, phone_err):
            check_plan(diffs, "plan_for_file", desk, text)

        run_write(diffs, "write-medium", probe, source, "out.jpg", "medium", tmp, write_corrected, panel_to_engine)
        run_write(diffs, "write-high", probe, source, "out.jpg", "high", tmp, write_corrected, panel_to_engine)
        run_write(diffs, "write-suffix", probe, source, "copy.png", "low", tmp, write_corrected, panel_to_engine)

        request = {
            "autoColor": True,
            "strength": "high",
            "fixes": ["highlights", "skin"],
            "portrait": {"blemishes": 10, "strength": 0},
            "grade": {"exposure": 0.25},
            "curve": "luma:0,0,0.4,0.7,1,1",
            "develop": "base=color",
        }
        write_json(tmp / "request.json", request)
        run_write(diffs, "write-request", probe, source, "out.jpg", str(tmp / "request.json"), tmp, write_corrected, panel_to_engine)
        write_json(tmp / "empty-fixes.json", {"autoColor": True, "strength": "medium", "fixes": []})
        run_write(
            diffs, "write-empty", probe, exif_path, "out.jpg", str(tmp / "empty-fixes.json"), tmp, write_corrected, panel_to_engine
        )
        write_json(tmp / "panel.json", {"exposure": 0.25, "contrast": 10})
        run_write(diffs, "write-panel", probe, png, "out.jpg", str(tmp / "panel.json"), tmp, write_corrected, panel_to_engine)

        preview_cases = [
            ("full", source, "medium", 0, 1, None, None, None, None, None),
            ("fit", source, "high", 48, 1, ["whiteBalance", "exposure", "contrast", "highlights"], None, {"contrast": 15}, None, None),
            ("before", source, "medium", 0, 0, None, None, None, None, "orient=90,0"),
            ("after-orient", source, "low", 80, 1, ["exposure"], {"blemishes": 10, "strength": 0}, None, None, "orient=90,0"),
            ("no-fixes", source, "high", 0, 1, [], None, None, "luma:0,0,1,1", "base=color"),
        ]
        for name, photo, strength, edge, corrected, fixes, portrait, grade, curve, develop in preview_cases:
            args_tail = [
                str(photo),
                str(tmp / f"preview-{name}.png"),
                "-" if strength is None else strength,
                str(edge),
                str(corrected),
            ]
            files = []
            for label, value, as_json in (
                ("fixes", fixes, True),
                ("portrait", portrait, True),
                ("grade", grade, True),
                ("curve", curve, False),
                ("develop", develop, False),
            ):
                if value is None:
                    files.append("-")
                    continue
                dest = tmp / f"preview-{name}-{label}.{'json' if as_json else 'txt'}"
                if as_json:
                    write_json(dest, value)
                    files.append(str(dest))
                else:
                    files.append(write_text(dest, value))
            desk, desk_err = call_desk(
                lambda photo=photo, strength=strength, edge=edge, corrected=corrected, fixes=fixes, portrait=portrait, grade=grade, curve=curve, develop=develop: np.asarray(
                    corrected_preview(
                        photo,
                        strength,
                        edge,
                        bool(corrected),
                        None if fixes is None else set(fixes),
                        portrait,
                        grade,
                        curve,
                        develop,
                    ).convert("RGB")
                )
            )
            _text, phone_err = call_probe(probe, ["edit-write", "preview", *args_tail, *files])
            if both_failed(diffs, f"preview {name}", desk_err, phone_err):
                continue
            with Image.open(tmp / f"preview-{name}.png") as phone:
                check_pixels(
                    diffs,
                    f"preview {name}",
                    desk,
                    np.asarray(phone.convert("RGB")),
                    "corrected_preview",
                )

        (tmp / "explicit-develop.txt").write_bytes(b"orient=90,0")
        explicit_desk, explicit_err = call_desk(
            lambda: write_corrected(exif_path, tmp / "explicit-desk.jpg", "medium", None, None, None, None, "orient=90,0")
        )
        explicit_text, explicit_phone = call_probe(
            probe,
            [
                "edit-write",
                "write",
                str(exif_path),
                str(tmp / "explicit-phone.jpg"),
                "medium",
                "-",
                "-",
                "-",
                "-",
                str(tmp / "explicit-develop.txt"),
            ],
        )
        if not both_failed(diffs, "write files", explicit_err, explicit_phone):
            check_plan(diffs, "write files plan", explicit_desk, explicit_text)
            check_jpeg(diffs, "write files", tmp / "explicit-desk.jpg", tmp / "explicit-phone.jpg")

        run_write(diffs, "missing-preset", probe, source, "out.jpg", str(tmp / "missing.json"), tmp, write_corrected, panel_to_engine)
        run_write(diffs, "bad-preset", probe, source, "out.jpg", "nope", tmp, write_corrected, panel_to_engine)

        if args.photos:
            for photo in iter_photos(Path(args.photos)):
                run_write(
                    diffs,
                    f"photo {photo.name}",
                    probe,
                    photo,
                    "out.jpg",
                    "medium",
                    tmp,
                    write_corrected,
                    panel_to_engine,
                )

        if args.presets:
            preset_root = Path(args.presets)
            files = [preset_root] if preset_root.is_file() else sorted(preset_root.rglob("*"))
            for preset in files:
                if not preset.is_file() or preset.suffix.lower() not in {".xmp", ".lrtemplate", ".dng"}:
                    continue
                run_write(
                    diffs,
                    f"preset {preset.name}",
                    probe,
                    source,
                    "out.jpg",
                    str(preset),
                    tmp,
                    write_corrected,
                    panel_to_engine,
                )

    return print_total(diffs)


if __name__ == "__main__":
    sys.exit(main())
