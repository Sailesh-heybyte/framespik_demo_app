"""Desktop vs probe for edit_profiles.

Command: ``edit-profile <name> <photo>``. The photo is not decoded. Its suffix
selects raw (``open_image.RAW_EXTS`` / ``isRawPath``) or rendered, which is
what ``list_profiles`` and ``look_xmp`` branch on.

List JSON is compared to ``json.dumps`` (ensure_ascii, ``", "`` / ``": "``).
Look XML and extra table blobs are byte-exact. Entry flags are exact. Scale,
``rgb_amount`` and panel numbers are float64 at relative 1e-12. LUT tiles are
float32 bit-exact (``.px``). Panel JSON is compared by value: ``pythonDumps``
prints a whole double as an integer, and ``json.dumps`` prints ``10.0``.

``import_profile`` and ``delete_imported`` are not called. They write the
user's edit-profiles folder.
"""

from __future__ import annotations

import json
import struct
from pathlib import Path

from edit_compare_common import (
    REL_F64,
    check_f32,
    iter_photos,
    make_parser,
    not_run,
    print_total,
    read_px,
    require_probe,
    run_probe,
    setup_desktop,
)

AMOUNTS = (0, 50, 100, 200, 250, -10, 12.5)
AMOUNT_LABELS = ("0", "50", "100", "200", "250", "-10", "12.5")
FIXED_NAMES = (
    "color",
    "monochrome",
    "Monochrome",
    " monochrome",
    "landscape",
    "neutral",
    "portrait",
    "standard",
    "vivid",
    "adobe-color",
    "embedded",
    "",
)
IDFOR = (
    {"uuid": "B952C231111CD8E0ECCF14B86BAA7077", "name": "Adobe Color"},
    {"uuid": "", "name": "Adobe Landscape"},
    {"uuid": "", "name": "monochrome"},
    {"uuid": "", "name": "Color"},
    {"uuid": "0CFE8F8AB5F63B2A73CE0B0077D20817", "name": "nope"},
    {"uuid": "not-a-uuid", "name": "color"},
    {},
)


class Reader:
    def __init__(self, data: bytes):
        self.data = data
        self.i = 0

    def line(self) -> str:
        j = self.data.find(b"\n", self.i)
        if j < 0:
            raise ValueError("truncated line")
        text = self.data[self.i : j].decode("ascii")
        self.i = j + 1
        return text

    def blob(self) -> bytes:
        n = int(self.line())
        if n < 0 or self.i + n > len(self.data):
            raise ValueError("truncated blob")
        body = self.data[self.i : self.i + n]
        self.i += n
        if self.i >= len(self.data) or self.data[self.i] != 10:
            raise ValueError("blob is not followed by a newline")
        self.i += 1
        return body

    def expect(self, text: str) -> None:
        got = self.line()
        if got != text:
            raise ValueError(f"expected {text!r}, got {got!r}")


def flag(text: str, name: str) -> bool:
    if text == f"{name} 1":
        return True
    if text == f"{name} 0":
        return False
    raise ValueError(f"expected {name} 0|1, got {text!r}")


def parse_probe(data: bytes) -> dict:
    reader = Reader(data)
    reader.expect("FPK-EDIT-PROFILE 1")
    raw = flag(reader.line(), "raw")
    reader.expect("list")
    listed = reader.blob()
    entry = None
    if reader.line() == "entry 1":
        entry = {
            "id": reader.blob(),
            "name": reader.blob(),
            "group": reader.blob(),
            "source": reader.blob(),
            "uuid": reader.blob(),
            "path": reader.blob(),
            "supportsAmount": flag(reader.line(), "supports"),
            "monochrome": flag(reader.line(), "mono"),
            "outputReferred": flag(reader.line(), "output"),
            "sceneReferred": flag(reader.line(), "scene"),
            "copyright": reader.blob(),
            "sortName": reader.blob(),
            "lookKey": reader.blob(),
            "rgbKey": reader.blob(),
        }
        amount = reader.line()
        if not amount.startswith("rgbamount ") or len(amount) != len("rgbamount ") + 16:
            raise ValueError(f"rgbamount hex, got {amount!r}")
        entry["rgbAmount"] = struct.unpack("<d", bytes.fromhex(amount.split()[1]))[0]
    layers = []
    for label in AMOUNT_LABELS:
        reader.expect(f"amount {label}")
        present = flag(reader.line(), "layer")
        layer = None
        if present:
            layer = {
                "monochrome": flag(reader.line(), "mono"),
                "scale": struct.unpack("<d", bytes.fromhex(reader.line().split()[1]))[0],
                "hasLook": flag(reader.line(), "look"),
                "hasRgb": flag(reader.line(), "rgb"),
            }
            reader.expect("panel")
            layer["panel"] = reader.blob()
            reader.expect("lookpx")
            layer["lookpx"] = reader.blob().decode("ascii")
            reader.expect("rgbpx")
            layer["rgbpx"] = reader.blob().decode("ascii")
        reader.expect("xml")
        xml = reader.blob()
        extra_line = reader.line()
        if not extra_line.startswith("extra "):
            raise ValueError(f"extra count, got {extra_line!r}")
        count = int(extra_line.split()[1])
        extra = [(reader.blob(), reader.blob()) for _ in range(count)]
        layers.append({"layer": layer, "xml": xml, "extra": extra})
    id_line = reader.line()
    if id_line != "idfor 7":
        raise ValueError(f"idfor 7, got {id_line!r}")
    ids = [reader.blob() for _ in range(7)]
    reader.expect("END")
    if reader.i != len(reader.data):
        raise ValueError("bytes after END")
    return {"raw": raw, "list": listed, "entry": entry, "layers": layers, "idfor": ids}


def numbers_close(left, right) -> bool:
    a = float(left)
    b = float(right)
    if a == b:
        return True
    scale = max(abs(a), abs(b), 1e-300)
    return abs(a - b) / scale <= REL_F64


def walk(diffs: list[str], path: str, desk, phone) -> None:
    if isinstance(desk, bool) or isinstance(phone, bool):
        if type(desk) is not bool or type(phone) is not bool or desk != phone:
            diffs.append(f"{path}: {desk!r} != {phone!r}")
        return
    if isinstance(desk, (int, float)) and isinstance(phone, (int, float)):
        if not numbers_close(desk, phone):
            diffs.append(f"{path}: {desk!r} != {phone!r}")
        return
    if isinstance(desk, str) and isinstance(phone, str):
        if desk != phone:
            diffs.append(f"{path}: strings differ")
        return
    if isinstance(desk, list) and isinstance(phone, list):
        if len(desk) != len(phone):
            diffs.append(f"{path}: length {len(desk)} != {len(phone)}")
            return
        for i, (a, b) in enumerate(zip(desk, phone)):
            walk(diffs, f"{path}[{i}]", a, b)
        return
    if isinstance(desk, dict) and isinstance(phone, dict):
        if set(desk) != set(phone):
            diffs.append(f"{path}: keys {sorted(desk)} != {sorted(phone)}")
            return
        for key in desk:
            walk(diffs, f"{path}.{key}", desk[key], phone[key])
        return
    diffs.append(f"{path}: types {type(desk).__name__} != {type(phone).__name__}")


def utf8(text: str) -> bytes:
    return text.encode("utf-8")


def photo_paths(args, raw_exts: set[str]) -> list[str]:
    found = [str(path) for path in iter_photos(args.photos)] if args.photos else []
    rendered = next((path for path in found if Path(path).suffix.lower() not in raw_exts), None)
    raw = next((path for path in found if Path(path).suffix.lower() in raw_exts), None)
    return [rendered or "rendered.jpg", raw or "photo.dng"]


def profile_names(catalog) -> list[str]:
    names = list(FIXED_NAMES)
    seen = set(names)
    for key in sorted(catalog()):
        if key not in seen:
            names.append(key)
            seen.add(key)
    return names


def compare_entry(diffs: list[str], tag: str, desk, phone) -> None:
    if desk is None:
        if phone is not None:
            diffs.append(f"{tag} entry: desktop has none")
        return
    if phone is None:
        diffs.append(f"{tag} entry: probe has none")
        return
    fields = (
        ("id", desk.id),
        ("name", desk.name),
        ("group", desk.group),
        ("source", desk.source),
        ("uuid", desk.uuid),
        ("path", "" if desk.path is None else str(desk.path)),
        ("copyright", desk.copyright),
        ("sortName", desk.sort_name),
        ("lookKey", desk.look_key),
        ("rgbKey", desk.rgb_key),
    )
    for key, value in fields:
        if phone[key] != utf8(value):
            diffs.append(f"{tag} entry {key}: bytes differ")
    flags = (
        ("supportsAmount", desk.supports_amount),
        ("monochrome", desk.monochrome),
        ("outputReferred", desk.output_referred),
        ("sceneReferred", desk.scene_referred),
    )
    for key, value in flags:
        if phone[key] != value:
            diffs.append(f"{tag} entry {key}: {phone[key]} != {value}")
    if not numbers_close(desk.rgb_amount, phone["rgbAmount"]):
        diffs.append(f"{tag} entry rgb_amount: {desk.rgb_amount!r} != {phone['rgbAmount']!r}")


def compare_layer(diffs: list[str], tag: str, desk, phone) -> None:
    if desk is None:
        if phone is not None:
            diffs.append(f"{tag} layer: desktop has none")
        return
    if phone is None:
        diffs.append(f"{tag} layer: probe has none")
        return
    if phone["monochrome"] != desk.monochrome:
        diffs.append(f"{tag} monochrome: {phone['monochrome']} != {desk.monochrome}")
    if not numbers_close(desk.scale, phone["scale"]):
        diffs.append(f"{tag} scale: {desk.scale!r} != {phone['scale']!r}")
    for kind, has, lut, path in (
        ("look", phone["hasLook"], desk.look_lut, phone["lookpx"]),
        ("rgb", phone["hasRgb"], desk.rgb_lut, phone["rgbpx"]),
    ):
        if (lut is None) != (not has):
            diffs.append(f"{tag} {kind} lut: desktop {'missing' if lut is None else 'present'}, probe has={has}")
            continue
        if lut is None:
            if path:
                diffs.append(f"{tag} {kind} px path set with no lut")
            continue
        if not path:
            diffs.append(f"{tag} {kind} lut: probe wrote no .px, op: profile_layer bake")
            continue
        tiles = read_px(Path(path))
        if tuple(tiles.shape) != tuple(lut.tiles.shape):
            diffs.append(f"{tag} {kind} lut: shape {tuple(lut.tiles.shape)} != {tuple(tiles.shape)}, op: profile_layer bake")
            continue
        check_f32(diffs, f"{tag} {kind} lut (op: profile_layer bake)", lut.tiles, tiles)
    try:
        parsed = json.loads(phone["panel"].decode("utf-8"))
    except (UnicodeError, json.JSONDecodeError) as exc:
        diffs.append(f"{tag} panel: {exc}")
        return
    walk(diffs, f"{tag} panel", desk.panel, parsed)


def main() -> int:
    parser = make_parser("Compare edit_profiles to the desktop.")
    args = parser.parse_args()
    missing = require_probe(args.probe)
    if missing is not None:
        return missing
    try:
        setup_desktop(args.desktop)
        from photoCulling.services.cullGrade.editing.edit_profiles import (
            catalog,
            list_profiles,
            look_xmp,
            profile_entry,
            profile_id_for_look,
            profile_layer,
        )
        from photoCulling.services.cullGrade.imaging.open_image import RAW_EXTS
    except Exception as exc:
        return not_run(f"desktop import failed: {exc}")

    diffs: list[str] = []
    names = profile_names(catalog)
    photos = photo_paths(args, RAW_EXTS)
    listed: set[bool] = set()
    checked_id = False
    for photo in photos:
        raw = Path(photo).suffix.lower() in RAW_EXTS
        for name in names:
            tag = f"name={name!r} photo={photo!r} raw={int(raw)}"
            try:
                data = run_probe(args.probe, ["edit-profile", name, photo], text=False)
                phone = parse_probe(data)
            except Exception as exc:
                diffs.append(f"{tag}: {exc}")
                continue
            if phone["raw"] != raw:
                diffs.append(f"{tag} raw flag: probe {int(phone['raw'])} != {int(raw)}")
            if raw not in listed:
                desk_list = json.dumps(list_profiles(raw), ensure_ascii=True).encode("utf-8")
                if phone["list"] != desk_list:
                    diffs.append(f"list raw={int(raw)}: json bytes differ ({len(desk_list)} desktop, {len(phone['list'])} probe)")
                listed.add(raw)
            compare_entry(diffs, tag, profile_entry(name), phone["entry"])
            for label, amount, row in zip(AMOUNT_LABELS, AMOUNTS, phone["layers"]):
                step = f"{tag} amount={label}"
                compare_layer(diffs, step, profile_layer(name, amount), row["layer"])
                block, extra = look_xmp(name, amount, raw)
                if row["xml"] != utf8(block):
                    diffs.append(f"{step} look xml: bytes differ")
                desk_extra = [(utf8(key), utf8(value)) for key, value in extra.items()]
                if row["extra"] != desk_extra:
                    diffs.append(f"{step} look extra: bytes differ")
            if not checked_id:
                for index, look in enumerate(IDFOR):
                    desk_id = profile_id_for_look(look, "").encode("utf-8")
                    if phone["idfor"][index] != desk_id:
                        diffs.append(f"profile_id_for_look case {index}: bytes differ")
                checked_id = True
    return print_total(diffs)


if __name__ == "__main__":
    raise SystemExit(main())
