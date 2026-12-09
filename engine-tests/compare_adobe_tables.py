"""Compare desktop adobe_tables.py with the edit-adobe probe.

Float32 results are bit-exact. ``_convert`` is the unfused sum
``s = r*m0; s = s+g*m1; s = s+b*m2``. Desktop ``np.einsum(..., optimize=True)``
matches ``rgb @ matrix.T`` and, on this machine, a fused multiply-add, so a
non-identity matrix is expected to differ. The check stays strict.

    python engine-tests/compare_adobe_tables.py --desktop <django> --probe <fpk_probe>
"""

from __future__ import annotations

import hashlib
import struct
import subprocess
import tempfile
import zlib
from pathlib import Path

import numpy as np

from edit_compare_common import (
    check_f32,
    le_hex,
    make_parser,
    print_total,
    read_px,
    require_probe,
    run_probe,
    setup_desktop,
    write_px,
)

ALPHABET = (
    "0123456789"
    "abcdefghijklmnopqrstuvwxyz"
    "ABCDEFGHIJKLMNOPQRSTUVWXYZ"
    ".-:+=^!/*?`'|()[]{}@%$#"
)
PRIMARIES = {"srgb": 0, "adobe": 1, "prophoto": 2, "p3": 3, "rec2020": 4}
GAMMAS = {"linear": 0, "srgb": 1, "1.8": 2, "2.2": 3, "rec2020": 4}


def b85(data: bytes) -> str:
    """Same framing as encode_blob, over an already packed byte string."""
    pad = (-len(data)) % 4
    padded = data + b"\0" * pad
    chars: list[str] = []
    for offset in range(0, len(padded), 4):
        value = struct.unpack("<I", padded[offset : offset + 4])[0]
        for _ in range(5):
            chars.append(ALPHABET[value % 85])
            value //= 85
    if pad:
        chars = chars[: len(chars) - 5 + (4 - pad) + 1]
    return "".join(chars)


def pack_look(deltas, srgb=False, version=1, low=0.0, high=2.0) -> bytes:
    val, hue, sat, channels = deltas.shape
    if channels != 3:
        raise ValueError("look channels")
    blob = struct.pack("<5I", 0, version, hue, sat, val)
    blob += np.ascontiguousarray(deltas, np.float32).tobytes()
    blob += struct.pack("<I", 1 if srgb else 0)
    if version >= 2:
        blob += struct.pack("<2d", float(low), float(high))
    return blob


def pack_rgb(raw, dimensions, divisions, primaries="srgb", gamma="srgb", gamut=0, bounds=None) -> bytes:
    blob = struct.pack("<4I", 1, 1, dimensions, divisions)
    blob += np.ascontiguousarray(raw, np.dtype("<u2")).tobytes()
    blob += struct.pack("<3I", PRIMARIES[primaries], GAMMAS[gamma], gamut)
    if bounds is not None:
        blob += struct.pack("<2d", float(bounds[0]), float(bounds[1]))
    return blob


def lines_of(text: str) -> dict[str, str]:
    out = {}
    for line in text.splitlines():
        if not line:
            continue
        key, _, rest = line.partition(" ")
        out[key] = rest
    return out


def check_error(diffs, probe, name, desk_message, probe_args):
    done = subprocess.run([str(probe), *probe_args], capture_output=True, text=True)
    phone = (done.stderr or "").strip()
    if done.returncode == 0 or phone != desk_message:
        diffs.append(f"{name}: desktop {desk_message!r} probe {phone!r} exit {done.returncode}")


def raise_message(fn) -> str:
    try:
        fn()
    except Exception as exc:
        return str(exc)
    return ""


def main() -> int:
    parser = make_parser("Compare desktop adobe_tables with the edit-adobe probe.")
    args = parser.parse_args()
    missing = require_probe(args.probe)
    if missing is not None:
        return missing
    setup_desktop(args.desktop)
    from photoCulling.services.cullGrade.editing import adobe_tables as desk

    diffs: list[str] = []
    try:
        compare(args.probe, desk, diffs)
    except Exception as exc:
        diffs.append(f"compare crashed: {type(exc).__name__}: {exc}")
    return print_total(diffs)


def compare(probe, desk, diffs: list[str]) -> None:
    rng = np.random.default_rng(6)
    with tempfile.TemporaryDirectory(prefix="fpk-adobe-") as tmp:
        root = Path(tmp)
        check_matrices(probe, desk, diffs)
        check_gamma(probe, desk, root, diffs)
        check_hsv(probe, desk, root, rng, diffs)
        check_convert(probe, desk, root, rng, diffs)
        check_blobs(probe, desk, root, diffs)
        check_parse(probe, desk, root, rng, diffs)
        check_apply(probe, desk, root, rng, diffs)
        check_bake(probe, desk, root, rng, diffs)


def check_matrices(probe, desk, diffs) -> None:
    text = run_probe(probe, ["edit-adobe", "matrices"])
    rows = {}
    for line in text.splitlines():
        kind, space, hex_bits = line.split(" ", 2)
        rows[(kind, space)] = hex_bits
    for space, matrix in desk.FROM_SRGB.items():
        check_f32(diffs, f"FROM_SRGB {space} _srgb_to", matrix, rows[("from", space)])
    for space, matrix in desk.TO_SRGB.items():
        check_f32(diffs, f"TO_SRGB {space} linalg.inv", matrix, rows[("to", space)])


def check_gamma(probe, desk, root: Path, diffs) -> None:
    cuts = np.array(
        [
            0.0,
            1.0,
            -0.25,
            1.5,
            0.0031308,
            0.04045,
            0.018053968510807,
            0.081242858298635,
            0.5,
            1e-8,
            0.99999994,
            0.25,
        ],
        dtype=np.float64,
    ).astype(np.float32)
    image = cuts.reshape(3, 4)
    src = root / "gamma.px"
    write_px(src, image)
    for gamma in ("linear", "srgb", "1.8", "2.2", "rec2020"):
        enc = root / f"enc-{gamma}.px"
        dec = root / f"dec-{gamma}.px"
        run_probe(probe, ["edit-adobe", "gamma", gamma, str(src), str(enc), str(dec)])
        check_f32(diffs, f"encode {gamma} _encode", desk._encode(image, gamma), read_px(enc))
        check_f32(diffs, f"decode {gamma} _decode", desk._decode(image, gamma), read_px(dec))
    cube = np.linspace(-0.1, 1.1, 36, dtype=np.float32).reshape(3, 4, 3)
    cube_path = root / "gamma3.px"
    write_px(cube_path, cube)
    enc = root / "enc3.px"
    dec = root / "dec3.px"
    run_probe(probe, ["edit-adobe", "gamma", "srgb", str(cube_path), str(enc), str(dec)])
    check_f32(diffs, "srgb_encode CV_32FC3 _encode", desk.srgb_encode(cube), read_px(enc))
    check_f32(diffs, "srgb_decode CV_32FC3 _decode", desk.srgb_decode(cube), read_px(dec))


def check_hsv(probe, desk, root: Path, rng, diffs) -> None:
    image = rng.random((5, 4, 3), dtype=np.float32)
    image[0, 0] = (0, 0, 0)
    image[0, 1] = (1, 1, 1)
    image[0, 2] = (0.2, 0.2, 0.9)
    image[0, 3] = (0.4, 0.9, 0.4)
    image[1, 0] = (-0.2, 0.3, 1.4)
    image[1, 1] = (0.0, 1.0, 0.0)
    src = root / "hsv.px"
    hue_path = root / "hue.px"
    rgb_path = root / "hsv-rgb.px"
    write_px(src, image)
    run_probe(probe, ["edit-adobe", "hsv", str(src), str(hue_path), str(rgb_path)])
    hue, sat, value = desk._rgb_to_hsv6(image)
    expect = np.stack([hue, sat, value], axis=-1).astype(np.float32)
    check_f32(diffs, "rgb_to_hsv6 _rgb_to_hsv6", expect, read_px(hue_path))
    flat = image.reshape(-1, 3)
    hue_f, sat_f, value_f = desk._rgb_to_hsv6(flat)
    back = desk._hsv6_to_rgb(hue_f, sat_f, value_f).reshape(image.shape)
    check_f32(diffs, "hsv6_to_rgb _hsv6_to_rgb", back, read_px(rgb_path))


def check_convert(probe, desk, root: Path, rng, diffs) -> None:
    image = rng.random((4, 5, 3), dtype=np.float32)
    image[0, 0] = (0, 0, 0)
    image[0, 1] = (1, 0.25, 0.5)
    src = root / "convert.px"
    write_px(src, image)
    for space in desk.FROM_SRGB:
        for which, matrix in (("from", desk.FROM_SRGB[space]), ("to", desk.TO_SRGB[space])):
            out = root / f"convert-{space}-{which}.px"
            run_probe(probe, ["edit-adobe", "convert", space, which, str(src), str(out)])
            check_f32(diffs, f"convert {space} {which} _convert", desk._convert(image, matrix), read_px(out))


def check_blobs(probe, desk, root: Path, diffs) -> None:
    helper_bad = False
    for n in (0, 1, 2, 3, 4, 5, 7, 15, 16, 31, 100, 1000):
        raw = bytes((i * 17 + n) & 0xFF for i in range(n))
        packed = struct.pack("<I", n) + zlib.compress(raw, 9)
        if b85(packed) != desk.encode_blob(raw):
            helper_bad = True
        src = root / f"raw-{n}.bin"
        text_path = root / f"blob-{n}.txt"
        out = root / f"dec-{n}.bin"
        phone_text = root / f"enc-{n}.txt"
        src.write_bytes(raw)
        text_path.write_bytes(desk.encode_blob(raw).encode("ascii"))
        stdout = run_probe(probe, ["edit-adobe", "blob-decode", str(text_path), "-", str(out)])
        if out.read_bytes() != raw:
            diffs.append(f"decode_blob len {n} decode_blob")
        key = stdout.split()[-1] if stdout.split() else ""
        if key != desk.table_key(raw):
            diffs.append(f"table_key len {n} table_key")
        run_probe(probe, ["edit-adobe", "blob-encode", str(src), str(phone_text)])
        if phone_text.read_bytes() != desk.encode_blob(raw).encode("ascii"):
            diffs.append(f"encode_blob len {n} encode_blob zlib.compress")
        if desk.decode_blob(phone_text.read_text("ascii")) != raw:
            diffs.append(f"encode_blob roundtrip len {n} decode_blob")
    if helper_bad:
        diffs.append("compare b85 helper disagrees with encode_blob")

    raw = b"abc"
    src = root / "abc.bin"
    src.write_bytes(raw)
    if run_probe(probe, ["edit-adobe", "key", str(src)]).strip() != hashlib.md5(raw).hexdigest().upper():
        diffs.append("table_key abc md5")
    empty = root / "empty.bin"
    empty.write_bytes(b"")
    if run_probe(probe, ["edit-adobe", "key", str(empty)]).strip() != hashlib.md5(b"").hexdigest().upper():
        diffs.append("table_key empty md5")

    text = desk.encode_blob(b"payload-key")
    key = desk.table_key(b"payload-key")
    messy = root / "messy.txt"
    messy.write_text("  " + text[:8] + "\n" + text[8:] + " \n", encoding="ascii")
    out = root / "messy.bin"
    run_probe(probe, ["edit-adobe", "blob-decode", str(messy), key.lower(), str(out)])
    if out.read_bytes() != b"payload-key":
        diffs.append("decode_blob whitespace and lowercase key decode_blob")

    bad_key = root / "badkey.txt"
    bad_key.write_text(text, encoding="ascii")
    message = raise_message(lambda: desk.decode_blob(text, "00"))
    check_error(diffs, probe, "decode_blob key mismatch", message, ["edit-adobe", "blob-decode", str(bad_key), "00", str(out)])

    short = root / "short.txt"
    short.write_text("abc", encoding="ascii")
    message = raise_message(lambda: desk.decode_blob("abc"))
    check_error(diffs, probe, "decode_blob too short", message, ["edit-adobe", "blob-decode", str(short), "-", str(out)])

    corrupt = b85(struct.pack("<I", 5) + b"notzlib!!")
    corrupt_path = root / "corrupt.txt"
    corrupt_path.write_text(corrupt, encoding="ascii")
    message = raise_message(lambda: desk.decode_blob(corrupt))
    check_error(diffs, probe, "decode_blob corrupt", message, ["edit-adobe", "blob-decode", str(corrupt_path), "-", str(out)])

    mismatch = b85(struct.pack("<I", 4) + zlib.compress(b"hello", 9))
    mismatch_path = root / "mismatch.txt"
    mismatch_path.write_text(mismatch, encoding="ascii")
    message = raise_message(lambda: desk.decode_blob(mismatch))
    check_error(
        diffs, probe, "decode_blob size mismatch", message, ["edit-adobe", "blob-decode", str(mismatch_path), "-", str(out)]
    )

    huge = root / "huge.txt"
    huge.write_bytes(b"A" * (8 * 1024 * 1024 * 2 + 1))
    message = raise_message(lambda: desk.decode_blob("A" * (8 * 1024 * 1024 * 2 + 1)))
    check_error(diffs, probe, "decode_blob too large", message, ["edit-adobe", "blob-decode", str(huge), "-", str(out)])


def check_parse(probe, desk, root: Path, rng, diffs) -> None:
    deltas = look_deltas(rng, 2, 6, 3)
    cases = [
        ("look-v1", pack_look(deltas, srgb=False, version=1)),
        ("look-v2", pack_look(deltas, srgb=True, version=2, low=-0.25, high=1.5)),
        ("look-bad-bounds", pack_look(deltas, version=2, low=2.0, high=1.0)),
        ("look-nan-bounds", pack_look(deltas, version=2, low=float("nan"), high=2.0)),
    ]
    raw3 = rng.integers(0, 65536, size=(2, 2, 2, 3), dtype=np.uint16)
    raw1 = rng.integers(0, 65536, size=(5, 3), dtype=np.uint16)
    cases.append(("rgb-3d", pack_rgb(raw3, 3, 2, "srgb", "srgb", 0, (0.2, 0.8))))
    cases.append(("rgb-1d", pack_rgb(raw1, 1, 5, "prophoto", "linear", 1, (0.0, 16.0))))
    cases.append(("rgb-high", pack_rgb(raw1, 1, 5, "adobe", "2.2", 0, (0.0, 16.1))))
    cases.append(("rgb-index", pack_rgb_index(raw1, 9, 9)))
    for name, blob in cases:
        path = root / f"{name}.bin"
        path.write_bytes(blob)
        got = lines_of(run_probe(probe, ["edit-adobe", "parse", str(path)]))
        check_parsed(diffs, name, desk.parse_table(blob), got)

    short = root / "too-short.bin"
    short.write_bytes(b"\x00" * 19)
    message = raise_message(lambda: desk.parse_table(b"\x00" * 19))
    check_error(diffs, probe, "parse_table too short", message, ["edit-adobe", "parse", str(short)])

    kind = root / "kind.bin"
    kind.write_bytes(struct.pack("<2I", 7, 1) + b"\x00" * 16)
    message = raise_message(lambda: desk.parse_table(kind.read_bytes()))
    check_error(diffs, probe, "parse_table unknown kind", message, ["edit-adobe", "parse", str(kind)])

    version = root / "look-ver.bin"
    version.write_bytes(struct.pack("<5I", 0, 3, 6, 2, 1) + b"\x00" * 24)
    message = raise_message(lambda: desk.parse_table(version.read_bytes()))
    check_error(diffs, probe, "parse_table unknown look version", message, ["edit-adobe", "parse", str(version)])

    span = root / "look-span.bin"
    span.write_bytes(struct.pack("<5I", 0, 1, 0, 2, 1) + b"\x00" * 8)
    message = raise_message(lambda: desk.parse_table(span.read_bytes()))
    check_error(diffs, probe, "parse_table look divisions", message, ["edit-adobe", "parse", str(span)])

    cut = pack_look(look_deltas(rng, 1, 2, 2))
    truncated = root / "look-cut.bin"
    truncated.write_bytes(cut[:24])
    message = raise_message(lambda: desk.parse_table(cut[:24]))
    check_error(diffs, probe, "parse_table look truncated", message, ["edit-adobe", "parse", str(truncated)])

    bad = look_deltas(rng, 1, 2, 2)
    bad[0, 0, 0, 0] = np.float32(np.nan)
    bad_path = root / "look-nan.bin"
    bad_path.write_bytes(pack_look(bad))
    message = raise_message(lambda: desk.parse_table(bad_path.read_bytes()))
    check_error(diffs, probe, "parse_table bad numbers", message, ["edit-adobe", "parse", str(bad_path)])

    rgb_ver = root / "rgb-ver.bin"
    rgb_ver.write_bytes(struct.pack("<4I", 1, 2, 1, 2) + b"\x00" * 32)
    message = raise_message(lambda: desk.parse_table(rgb_ver.read_bytes()))
    check_error(diffs, probe, "parse_table unknown rgb version", message, ["edit-adobe", "parse", str(rgb_ver)])

    rgb_dim = root / "rgb-dim.bin"
    rgb_dim.write_bytes(struct.pack("<4I", 1, 1, 2, 2) + b"\x00" * 32)
    message = raise_message(lambda: desk.parse_table(rgb_dim.read_bytes()))
    check_error(diffs, probe, "parse_table rgb dimensions", message, ["edit-adobe", "parse", str(rgb_dim)])


def pack_rgb_index(raw, primaries, gamma) -> bytes:
    n = raw.shape[0]
    blob = struct.pack("<4I", 1, 1, 1, n)
    blob += np.ascontiguousarray(raw, np.dtype("<u2")).tobytes()
    blob += struct.pack("<3I", primaries, gamma, 0)
    return blob


def look_deltas(rng, val, hue, sat) -> np.ndarray:
    deltas = rng.normal(size=(val, hue, sat, 3)).astype(np.float32)
    deltas[..., 0] *= np.float32(12)
    deltas[..., 1] = np.float32(1) + deltas[..., 1] * np.float32(0.05)
    deltas[..., 2] = np.float32(1) + deltas[..., 2] * np.float32(0.05)
    return deltas


def check_parsed(diffs, name, table, got) -> None:
    if hasattr(table, "hue_divisions"):
        fields = {
            "kind": "look",
            "hue": str(table.hue_divisions),
            "sat": str(table.sat_divisions),
            "val": str(table.val_divisions),
            "srgb": "1" if table.srgb_encoded else "0",
            "min": struct.pack("<d", table.min_amount).hex(),
            "max": struct.pack("<d", table.max_amount).hex(),
            "deltas": le_hex(table.deltas, np.float32),
        }
    else:
        fields = {
            "kind": "rgb",
            "dimensions": str(table.dimensions),
            "divisions": str(table.divisions),
            "primaries": table.primaries,
            "gamma": table.gamma,
            "gamut": "1" if table.gamut_extend else "0",
            "min": struct.pack("<d", table.min_amount).hex(),
            "max": struct.pack("<d", table.max_amount).hex(),
            "samples": le_hex(table.samples, np.float32),
        }
    for key, expect in fields.items():
        if got.get(key) != expect:
            diffs.append(f"parse {name} {key} parse_table")


def check_apply(probe, desk, root: Path, rng, diffs) -> None:
    image = rng.random((5, 4, 3), dtype=np.float32)
    image[0, 0] = (0, 0, 0)
    image[0, 1] = (1, 1, 1)
    image[0, 2] = (-0.15, 0.4, 1.2)
    flat = rng.random((7, 3), dtype=np.float32)
    deltas = look_deltas(rng, 2, 6, 3)
    one = look_deltas(rng, 1, 4, 2)
    for name, blob, picture, command, amount in (
        ("look-pro-srgb", pack_look(deltas, True, 2, 0.0, 2.0), image, "look-prophoto", "1"),
        ("look-pro-linear", pack_look(deltas, False), image, "look-prophoto", "1.25"),
        ("look-pro-flat", pack_look(one, True), flat, "look-prophoto", "0.8"),
        ("look-pro-zero", pack_look(deltas), image, "look-prophoto", "0"),
        ("look-pro-neg", pack_look(deltas, True, 2, -0.5, 2.0), image, "look-prophoto", "-0.1"),
        ("look-srgb", pack_look(deltas, True), image, "look", "1"),
        ("look-zero", pack_look(deltas), image, "look", "-1"),
        ("look-clip", pack_look(deltas, False, 2, 0.0, 1.5), image, "look", "3"),
    ):
        apply_case(probe, desk, root, name, blob, picture, command, amount, diffs)

    raw3 = rng.integers(0, 65536, size=(2, 2, 2, 3), dtype=np.uint16)
    raw1 = rng.integers(0, 65536, size=(6, 3), dtype=np.uint16)
    for name, blob, picture, amount in (
        ("rgb-srgb-3d", pack_rgb(raw3, 3, 2, "srgb", "srgb"), image, "1"),
        ("rgb-srgb-1d", pack_rgb(raw1, 1, 6, "srgb", "linear"), flat, "0.5"),
        ("rgb-srgb-gamma", pack_rgb(raw1, 1, 6, "srgb", "2.2"), image, "1"),
        ("rgb-prophoto", pack_rgb(raw3, 3, 2, "prophoto", "srgb"), image, "1"),
        ("rgb-zero", pack_rgb(raw3, 3, 2, "srgb", "srgb"), image, "0"),
        ("rgb-min", pack_rgb(raw3, 3, 2, "srgb", "linear", bounds=(0.4, 1.0)), image, "0"),
        ("rgb-neg", pack_rgb(raw3, 3, 2, "srgb", "srgb", bounds=(0.0, 1.0)), image, "-0.2"),
    ):
        apply_case(probe, desk, root, name, blob, picture, "rgb", amount, diffs)


def apply_case(probe, desk, root, name, blob, picture, command, amount, diffs) -> None:
    table_path = root / f"{name}.bin"
    src = root / f"{name}-in.px"
    out = root / f"{name}-out.px"
    table_path.write_bytes(blob)
    write_px(src, picture)
    run_probe(probe, ["edit-adobe", command, str(table_path), amount, str(src), str(out)])
    table = desk.parse_table(blob)
    value = float(amount)
    if command == "look":
        expect = desk.apply_look_table(picture, table, value)
        op = "apply_look_table"
    elif command == "look-prophoto":
        expect = desk.apply_look_table_prophoto(picture, table, value)
        op = "apply_look_table_prophoto"
    else:
        expect = desk.apply_rgb_table(picture, table, value)
        op = "apply_rgb_table"
    check_f32(diffs, f"{name} {op}", expect, read_px(out))


def check_bake(probe, desk, root: Path, rng, diffs) -> None:
    image = rng.random((4, 5, 3), dtype=np.float32)
    image[0, 0] = (0, 0, 0)
    image[0, 1] = (1, 1, 1)
    image[1, 0] = (0.25, 0.5, 0.75)
    src = root / "bake-in.px"
    write_px(src, image)
    tiles = root / "id-tiles.px"
    out = root / "id-out.px"
    run_probe(probe, ["edit-adobe", "bake", "identity", "-", "1", "5", str(src), str(tiles), str(out)])
    lut = desk.bake(lambda grid: grid, 5)
    check_f32(diffs, "bake identity bake", lut.tiles, read_px(tiles))
    check_f32(diffs, "bake identity apply_baked cv2.remap", desk.apply_baked(image, lut), read_px(out))

    deltas = look_deltas(rng, 1, 4, 2)
    blob = pack_look(deltas, False)
    table_path = root / "bake-look.bin"
    table_path.write_bytes(blob)
    table = desk.parse_table(blob)
    tiles = root / "look-tiles.px"
    out = root / "look-out.px"
    run_probe(probe, ["edit-adobe", "bake", "look", str(table_path), "1", "4", str(src), str(tiles), str(out)])
    lut = desk.bake(lambda grid, table=table: desk.apply_look_table(grid, table, 1.0), 4)
    check_f32(diffs, "bake look bake apply_look_table", lut.tiles, read_px(tiles))
    check_f32(diffs, "bake look apply_baked cv2.remap", desk.apply_baked(image, lut), read_px(out))

    raw = rng.integers(0, 65536, size=(2, 2, 2, 3), dtype=np.uint16)
    blob = pack_rgb(raw, 3, 2, "srgb", "srgb")
    table_path = root / "bake-rgb.bin"
    table_path.write_bytes(blob)
    table = desk.parse_table(blob)
    tiles = root / "rgb-tiles.px"
    out = root / "rgb-out.px"
    run_probe(probe, ["edit-adobe", "bake", "rgb", str(table_path), "1", "4", str(src), str(tiles), str(out)])
    lut = desk.bake(lambda grid, table=table: desk.apply_rgb_table(grid, table, 1.0), 4)
    check_f32(diffs, "bake rgb srgb bake apply_rgb_table", lut.tiles, read_px(tiles))

    size = 3
    synthetic = rng.random((size, size * size, 3), dtype=np.float32)
    tile_path = root / "synth-tiles.px"
    baked_out = root / "synth-out.px"
    write_px(tile_path, synthetic)
    run_probe(probe, ["edit-adobe", "baked", str(tile_path), str(size), str(src), str(baked_out)])
    shared = desk.BakedLut(size=size, tiles=synthetic)
    check_f32(diffs, "apply_baked shared tiles cv2.remap", desk.apply_baked(image, shared), read_px(baked_out))


if __name__ == "__main__":
    raise SystemExit(main())
