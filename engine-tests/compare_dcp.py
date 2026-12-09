"""Compare desktop camera_raw.dcp with the edit-dcp probe.

Float64 values use a relative tolerance of 1e-12. Float32 hue and look deltas
are bit-exact. Paths are compared as pathlib would print them.
"""

from __future__ import annotations

import os
import struct
import sys
import tempfile
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent))

from edit_compare_common import (
    check_f32,
    check_f64,
    make_parser,
    print_total,
    require_probe,
    run_probe,
    setup_desktop,
)

ENV = "FRAMESPIK_ADOBE_CAMERA_PROFILES"
TYPE_SIZE = {1: 1, 2: 1, 3: 2, 4: 4, 5: 8, 7: 1, 8: 2, 9: 4, 10: 8, 11: 4, 12: 8}


class Env:
    def __init__(self, value: str):
        self.value = value
        self.old = os.environ.get(ENV)

    def __enter__(self):
        os.environ[ENV] = self.value
        return self

    def __exit__(self, *_args):
        if self.old is None:
            os.environ.pop(ENV, None)
        else:
            os.environ[ENV] = self.old
        return False


class Builder:
    def __init__(self, endian: str = "<"):
        self.endian = endian
        self.entries: list[tuple[int, int, int, bytes]] = []

    def add(self, tag: int, kind: int, items: int, payload: bytes) -> None:
        expect = TYPE_SIZE.get(kind, 1) * items
        if len(payload) != expect:
            raise ValueError(f"tag {tag} payload {len(payload)} != {expect}")
        self.entries.append((tag, kind, items, payload))

    def ascii(self, tag: int, text: str) -> None:
        raw = text.encode("latin-1") + b"\0"
        self.add(tag, 2, len(raw), raw)

    def shorts(self, tag: int, values: list[int]) -> None:
        self.add(tag, 3, len(values), struct.pack(self.endian + f"{len(values)}H", *values))

    def longs(self, tag: int, values: list[int]) -> None:
        self.add(tag, 4, len(values), struct.pack(self.endian + f"{len(values)}I", *values))

    def rationals(self, tag: int, pairs: list[tuple[int, int]], signed: bool = True) -> None:
        flat: list[int] = []
        for num, den in pairs:
            flat.extend((num, den))
        code = "i" if signed else "I"
        self.add(tag, 10 if signed else 5, len(pairs), struct.pack(self.endian + f"{len(flat)}{code}", *flat))

    def floats(self, tag: int, values: list[float]) -> None:
        self.add(tag, 11, len(values), struct.pack(self.endian + f"{len(values)}f", *[np.float32(v) for v in values]))

    def doubles(self, tag: int, values: list[float]) -> None:
        self.add(tag, 12, len(values), struct.pack(self.endian + f"{len(values)}d", *[np.float64(v) for v in values]))

    def build(self, gap: int = 0) -> bytes:
        end = self.endian
        count = len(self.entries)
        ifd_pos = 8 + gap
        ifd_size = 2 + count * 12 + 4
        cursor = ifd_pos + ifd_size
        chunks: list[bytes] = []
        records: list[bytes] = []
        for tag, kind, items, payload in self.entries:
            if len(payload) <= 4:
                field = payload + b"\0" * (4 - len(payload))
            else:
                field = struct.pack(end + "I", cursor)
                chunks.append(payload)
                cursor += len(payload)
            records.append(struct.pack(end + "HH", tag, kind) + struct.pack(end + "I", items) + field)
        out = bytearray()
        out += b"II" if end == "<" else b"MM"
        out += b"RC"
        out += struct.pack(end + "I", ifd_pos)
        out += b"\0" * gap
        out += struct.pack(end + "H", count)
        for record in records:
            out += record
        out += struct.pack(end + "I", 0)
        for chunk in chunks:
            out += chunk
        return bytes(out)


def hx(text: str) -> str:
    return text.encode("utf-8").hex()


def unhex_text(token: str):
    if token == "-":
        return None
    if token == ".":
        return ""
    return bytes.fromhex(token).decode("utf-8")


def le_f64(token: str) -> np.ndarray:
    if token in ("-", "."):
        return np.zeros(0, dtype=np.float64)
    return np.frombuffer(bytes.fromhex(token), dtype="<f8").copy()


def le_f32(token: str) -> np.ndarray:
    if token in ("-", "."):
        return np.zeros(0, dtype=np.float32)
    return np.frombuffer(bytes.fromhex(token), dtype="<f4").copy()


def matrix_hex(matrix: np.ndarray) -> str:
    return np.ascontiguousarray(matrix, dtype="<f8").tobytes().hex()


def same_path(desk: Path | None, token: str) -> bool:
    if desk is None:
        return token == "-"
    phone = unhex_text(token)
    if phone is None:
        return False
    return str(desk) == str(Path(phone))


def probe_lines(probe: str, args: list[str]) -> list[str]:
    return run_probe(probe, ["edit-dcp", *args]).splitlines()


def parse_block(lines: list[str], index: int) -> tuple[dict, int]:
    if index >= len(lines) or lines[index] != "PROFILE":
        raise ValueError(f"expected PROFILE, got {lines[index:index + 1]}")
    block: dict = {"tags": []}
    index += 1
    while index < len(lines) and lines[index] != "END":
        parts = lines[index].split(" ")
        kind = parts[0]
        if kind == "E":
            block["endian"] = parts[1]
        elif kind == "T":
            block["tags"].append(
                {"tag": int(parts[1]), "kind": int(parts[2]), "items": int(parts[3]), "payload": parts[4], "numbers": parts[5]}
            )
        elif kind in ("hue1", "hue2", "look"):
            block[kind] = None if parts[1] == "-" else parts[1:]
        else:
            block[kind] = parts[1]
        index += 1
    if index >= len(lines) or lines[index] != "END":
        raise ValueError("profile block did not end")
    return block, index + 1


def desk_numbers(dcp, end: str, entry):
    values = dcp.tag_numbers(end, entry)
    if values is None:
        return "-"
    if values.size == 0:
        return "."
    flat = np.ascontiguousarray(values, dtype="<f8").reshape(-1)
    return flat.tobytes().hex()


def compare_profile(
    diffs: list[str], name: str, dcp, end_tags, profile, block: dict, with_tags: bool, check_path: bool = True
) -> None:
    if with_tags:
        if block.get("endian") != end_tags[0]:
            diffs.append(f"{name}: endian {end_tags[0]!r} != {block.get('endian')!r}")
        phone_tags = {item["tag"]: item for item in block.get("tags", [])}
        desk_tags = end_tags[1]
        if set(phone_tags) != set(desk_tags):
            diffs.append(f"{name}: tags {sorted(desk_tags)} != {sorted(phone_tags)}")
        for tag, entry in desk_tags.items():
            phone = phone_tags.get(tag)
            if phone is None:
                continue
            if phone["kind"] != entry[0] or phone["items"] != entry[1]:
                diffs.append(f"{name}: tag {tag} kind/items differ")
            payload = entry[2].hex() if entry[2] else "."
            if phone["payload"] != payload:
                diffs.append(f"{name}: tag {tag} payload differs")
            numbers = desk_numbers(dcp, end_tags[0], entry)
            if numbers == "-" or phone["numbers"] == "-":
                if numbers != phone["numbers"]:
                    diffs.append(f"{name}: tag {tag} numbers none-ness differs")
            else:
                check_f64(diffs, f"{name}: tag {tag}", le_f64(numbers), le_f64(phone["numbers"]))
    if check_path and not same_path(profile.path, block["path"]):
        diffs.append(f"{name}: path {profile.path!s} != {unhex_text(block['path'])!s}")
    if profile.camera_model != unhex_text(block["camera"]):
        diffs.append(f"{name}: camera {profile.camera_model!r} != {unhex_text(block['camera'])!r}")
    if profile.name != unhex_text(block["name"]):
        diffs.append(f"{name}: name {profile.name!r} != {unhex_text(block['name'])!r}")
    if profile.illuminant_1 != int(block["i1"]) or profile.illuminant_2 != int(block["i2"]):
        diffs.append(f"{name}: illuminants differ")
    if int(profile.dual_illuminant) != int(block["dual"]):
        diffs.append(f"{name}: dual illuminant differs")
    for label, desk in (
        ("c1", profile.color_matrix_1),
        ("c2", profile.color_matrix_2),
        ("f1", profile.forward_matrix_1),
        ("f2", profile.forward_matrix_2),
    ):
        token = block[label]
        if desk is None or token == "-":
            if (desk is None) != (token == "-"):
                diffs.append(f"{name}: {label} presence differs")
        else:
            check_f64(diffs, f"{name}: {label}", desk.reshape(-1), le_f64(token))
    check_f64(diffs, f"{name}: offset", [profile.baseline_exposure_offset], le_f64(block["offset"]))
    if profile.default_black_render != int(block["black"]):
        diffs.append(f"{name}: black render differs")
    if profile.tone_curve is None or block["curve"] == "-":
        if (profile.tone_curve is None) != (block["curve"] == "-"):
            diffs.append(f"{name}: tone curve presence differs")
    else:
        check_f64(diffs, f"{name}: curve", profile.tone_curve.reshape(-1), le_f64(block["curve"]))
    for label, desk in (("hue1", profile.hue_sat_map_1), ("hue2", profile.hue_sat_map_2), ("look", profile.look_table)):
        phone = block[label]
        if desk is None or phone is None:
            if (desk is None) != (phone is None):
                diffs.append(f"{name}: {label} presence differs")
            continue
        hue, sat, val, srgb, min_hex, max_hex, deltas = phone
        if (desk.hue_divisions, desk.sat_divisions, desk.val_divisions, int(desk.srgb_encoded)) != (
            int(hue),
            int(sat),
            int(val),
            int(srgb),
        ):
            diffs.append(f"{name}: {label} shape differs")
        check_f64(diffs, f"{name}: {label} min", [desk.min_amount], le_f64(min_hex))
        check_f64(diffs, f"{name}: {label} max", [desk.max_amount], le_f64(max_hex))
        check_f32(diffs, f"{name}: {label} deltas", desk.deltas.reshape(-1), le_f32(deltas))


def compare_parse(diffs: list[str], dcp, probe: str, name: str, data: bytes, path: Path) -> None:
    path.write_bytes(data)
    try:
        profile = dcp.parse_dcp(data, path)
        ifd = dcp.read_ifd0(data)
        error = None
    except dcp.ProfileError as exc:
        profile = None
        ifd = None
        error = str(exc)
    try:
        lines = probe_lines(probe, ["parse", hx(str(path))])
    except RuntimeError as exc:
        diffs.append(f"{name}: probe failed: {exc}")
        return
    if error is not None:
        if lines[:1] != ["ERROR"] or (len(lines) < 2 or lines[1] != error):
            diffs.append(f"{name}: error {error!r} != {lines[:2]}")
        return
    if lines[:1] == ["ERROR"]:
        diffs.append(f"{name}: probe error {lines[1] if len(lines) > 1 else ''}")
        return
    block, _end = parse_block(lines, 0)
    compare_profile(diffs, name, dcp, ifd, profile, block, True)


def compare_names(diffs: list[str], dcp, probe: str) -> None:
    cameras = [
        "",
        "   ",
        "Canon EOS R5",
        "NIKON CORPORATION NIKON Z 6",
        "  NIKON   CORPORATION\tNIKON Z 6  ",
        "RICOH IMAGING GR III",
        "OM DIGITAL SOLUTIONS OM-1",
        "NIKON CORPORATION N\u0130KON Z 6",
        "Omni \u212aOne",
    ]
    for camera in cameras:
        desk = dcp.camera_names(camera)
        try:
            lines = probe_lines(probe, ["names", hx(camera)])
        except RuntimeError as exc:
            diffs.append(f"names {camera!r}: probe failed: {exc}")
            continue
        if lines[:1] != ["NAMES"] or len(lines) < 2:
            diffs.append(f"names {camera!r}: bad probe output")
            continue
        count = int(lines[1])
        got = [unhex_text(line) for line in lines[2 : 2 + count]]
        if got != desk:
            diffs.append(f"names {camera!r}: {desk!r} != {got!r}")


def compare_roots(diffs: list[str], dcp, probe: str, root: Path, missing: Path) -> None:
    value = os.pathsep.join((str(root), str(missing), "", str(root / "also")))
    (root / "also").mkdir(parents=True)
    with Env(value):
        desk = [str(path) for path in dcp.profile_roots()]
        try:
            lines = probe_lines(probe, ["roots"])
        except RuntimeError as exc:
            diffs.append(f"roots: probe failed: {exc}")
            return
    if lines[:1] != ["ROOTS"] or len(lines) < 2:
        diffs.append("roots: bad probe output")
        return
    count = int(lines[1])
    got = [str(Path(unhex_text(line))) for line in lines[2 : 2 + count]]
    if got != desk:
        diffs.append(f"roots: {desk!r} != {got!r}")


def compare_find(diffs: list[str], dcp, probe: str, label: str, root: Path, camera: str, profile_name: str, matrix, expect_path: bool) -> None:
    with Env(str(root)):
        desk = dcp.find_profile(camera, profile_name, None if matrix is None else np.asarray(matrix, dtype=np.float64))
        matrix_arg = "-" if matrix is None else matrix_hex(np.asarray(matrix, dtype=np.float64))
        try:
            lines = probe_lines(probe, ["find", hx(camera), hx(profile_name), matrix_arg])
        except RuntimeError as exc:
            diffs.append(f"{label}: probe failed: {exc}")
            return
    if lines[:1] != ["RESULT"]:
        diffs.append(f"{label}: bad probe output {lines[:2]}")
        return
    if desk is None:
        if lines[1:2] != ["NONE"]:
            diffs.append(f"{label}: desktop None, probe {lines[1:3]}")
        return
    if lines[1:2] == ["NONE"]:
        diffs.append(f"{label}: desktop found {desk.path}, probe None")
        return
    block, _end = parse_block(lines, 1)
    if expect_path and not same_path(desk.path, block["path"]):
        diffs.append(f"{label}: path {desk.path} != {unhex_text(block['path'])}")
    compare_profile(diffs, label, dcp, None, desk, block, False)


def main() -> int:
    parser = make_parser("Compare camera_raw.dcp with edit-dcp")
    args = parser.parse_args()
    missing = require_probe(args.probe)
    if missing is not None:
        return missing
    setup_desktop(args.desktop)
    from photoCulling.services.cullGrade.editing.camera_raw import dcp

    diffs: list[str] = []
    compare_names(diffs, dcp, args.probe)

    with tempfile.TemporaryDirectory(prefix="fpk-dcp-") as tmp:
        root = Path(tmp)
        rich = Builder()
        rich.ascii(50708, "NIKON\xa0")
        rich.ascii(50936, "  Adobe Standard ")
        rich.rationals(50778, [(21, 2)])
        rich.shorts(50779, [21])
        ones = [(1, 1)] * 9
        real = [(1, 3), (-2, 4), (9, 2), (5, 1), (7, 3), (2, 1), (4, 5), (8, 3), (11, 7)]
        rich.rationals(50721, ones)
        rich.rationals(50721, real)
        rich.rationals(50722, real)
        forward = [(1, 0), (3, 2), (5, 4), (0, 5), (-3, 2), (1, 1), (2, 2), (9, 8), (1, 6)]
        rich.rationals(50964, forward)
        rich.rationals(50965, forward)
        rich.floats(50940, [0.0, 0.0, 0.25, 0.2, 1.0, 1.0])
        rich.rationals(51109, [(-1, 2)])
        rich.floats(51110, [1.9])
        rich.longs(50937, [2, 2, 1])
        hue = [0.1 * (i + 1) for i in range(12)]
        rich.floats(50938, hue)
        rich.floats(50939, [0.2] * 12)
        rich.longs(51107, [1])
        rich.longs(50981, [2, 2])
        rich.doubles(50982, [0.1] * 12)
        rich.longs(51108, [0])
        rich.add(65000, 1, 3, b"\x01\x02\x03")
        rich.rationals(65001, [(1, 0), (4000000000, 3)], signed=False)
        rich.doubles(65002, [0.1, -0.0])
        rich_path = root / "Rich Profile.dcp"
        compare_parse(diffs, dcp, args.probe, "parse-rich", rich.build(gap=4), rich_path)

        big = Builder(">")
        big.ascii(50936, "Big")
        big.shorts(50778, [17])
        big.rationals(50721, real)
        compare_parse(diffs, dcp, args.probe, "parse-be", big.build(), root / "Big.dcp")

        stem = Builder()
        stem.ascii(50936, " ")
        stem.rationals(50721, real)
        stem.floats(50940, [0.0, 0.0])
        compare_parse(diffs, dcp, args.probe, "parse-stem", stem.build(), root / "Stem Name.dcp")

        odd = Builder()
        odd.rationals(50721, real)
        odd.floats(50940, [0.0, 0.1, 0.2, 0.3, 0.4])
        compare_parse(diffs, dcp, args.probe, "parse-odd-curve", odd.build(), root / "Odd.dcp")

        bare = Builder()
        bare.ascii(50936, "No Matrix")
        compare_parse(diffs, dcp, args.probe, "parse-no-matrix", bare.build(), root / "None.dcp")
        compare_parse(diffs, dcp, args.probe, "parse-magic", b"hello!!!", root / "Magic.dcp")
        compare_parse(diffs, dcp, args.probe, "parse-short", b"II", root / "Short.dcp")
        truncated = rich.build()[:24]
        compare_parse(diffs, dcp, args.probe, "parse-truncated", truncated, root / "Cut.dcp")

        (root / "also-missing").mkdir()
        compare_roots(diffs, dcp, args.probe, root / "profiles-a", root / "does-not-exist")

        standard = root / "named" / "Adobe Standard"
        standard.mkdir(parents=True)
        named = Builder()
        named.ascii(50708, "Namehit 42")
        named.ascii(50936, "Namehit 42 Adobe Standard")
        named.rationals(50721, real)
        named_path = standard / "Namehit 42 Adobe Standard.dcp"
        named_path.write_bytes(named.build())
        compare_find(diffs, dcp, args.probe, "find-name", root / "named", "Namehit 42", "Adobe Standard", None, True)
        compare_find(diffs, dcp, args.probe, "find-case", root / "named", "Namehit 42", "adobe standard", None, False)

        corrupt_root = root / "corrupt"
        (corrupt_root / "Adobe Standard").mkdir(parents=True)
        (corrupt_root / "Adobe Standard" / "Corrupt 9 Adobe Standard.dcp").write_bytes(b"XXXX")
        compare_find(diffs, dcp, args.probe, "find-corrupt", corrupt_root, "Corrupt 9", "Adobe Standard", None, False)

        sort_root = root / "sort" / "Adobe Standard"
        sort_root.mkdir(parents=True)
        left = Builder()
        left.rationals(50721, [(9, 2)] * 9)
        right = Builder()
        right.rationals(50721, [(9, 2)] * 9)
        (sort_root / "Zebron b.dcp").write_bytes(left.build())
        (sort_root / "zebron A.dcp").write_bytes(right.build())
        compare_find(
            diffs,
            dcp,
            args.probe,
            "find-matrix-sort",
            root / "sort",
            "Zebron 9000",
            "Adobe Standard",
            np.full((3, 3), 4.5),
            True,
        )

        cache_src = root / "cache-src.dcp"
        src = Builder()
        src.rationals(50721, real)
        cache_src.write_bytes(src.build())
        py_neg = root / "neg-py"
        cpp_neg = root / "neg-cpp"
        for folder in (py_neg, cpp_neg):
            (folder / "Adobe Standard").mkdir(parents=True)
        camera = "Zzqcache Neg 77"
        with Env(str(py_neg)):
            first = dcp.find_profile(camera)
            (py_neg / "Adobe Standard" / f"{camera} Adobe Standard.dcp").write_bytes(cache_src.read_bytes())
            second = dcp.find_profile(camera)
        with Env(str(cpp_neg)):
            try:
                lines = probe_lines(args.probe, ["cache-negative", hx(str(cpp_neg)), hx(camera), hx(str(cache_src))])
            except RuntimeError as exc:
                diffs.append(f"cache-negative: probe failed: {exc}")
                lines = []
        if first is not None or second is not None:
            diffs.append("cache-negative: desktop did not keep the negative cache")
        if lines[:2] != ["RESULT", "NONE"] or lines[2:4] != ["RESULT", "NONE"]:
            diffs.append(f"cache-negative: probe {lines[:4]}")

        first_matrix = np.full((3, 3), 1.00004)
        second_matrix = np.full((3, 3), 1.000049)
        if tuple(np.round(first_matrix, 4).ravel()) != tuple(np.round(second_matrix, 4).ravel()):
            diffs.append("cache-matrix: chosen matrices do not share an np.round key")
        else:
            matrix_src = root / "matrix-src.dcp"
            built = Builder()
            built.doubles(50721, second_matrix.reshape(-1).tolist())
            matrix_src.write_bytes(built.build())
            py_mat = root / "mat-py"
            cpp_mat = root / "mat-cpp"
            for folder in (py_mat, cpp_mat):
                (folder / "Adobe Standard").mkdir(parents=True)
            brand_camera = "Cachebrand 1"
            dest_name = "Cachebrand Other.dcp"
            with Env(str(py_mat)):
                before = dcp.find_profile(brand_camera, dcp.STANDARD_NAME, first_matrix)
                (py_mat / "Adobe Standard" / dest_name).write_bytes(matrix_src.read_bytes())
                after = dcp.find_profile(brand_camera, dcp.STANDARD_NAME, second_matrix)
            with Env(str(cpp_mat)):
                try:
                    lines = probe_lines(
                        args.probe,
                        [
                            "cache-matrix",
                            hx(str(cpp_mat)),
                            hx(brand_camera),
                            matrix_hex(first_matrix),
                            matrix_hex(second_matrix),
                            hx(str(matrix_src)),
                            hx(dest_name),
                        ],
                    )
                except RuntimeError as exc:
                    diffs.append(f"cache-matrix: probe failed: {exc}")
                    lines = []
            if before is not None or after is not None:
                diffs.append("cache-matrix: desktop round-key cache missed")
            if lines[:2] != ["RESULT", "NONE"] or lines[2:4] != ["RESULT", "NONE"]:
                diffs.append(f"cache-matrix: probe {lines[:4]}")

        cached = Builder()
        cached.ascii(50936, "Cached")
        cached.rationals(50721, real)
        cached.floats(50940, [0.0, 0.0, 1.0, 1.0])
        py_file = root / "cache-py.dcp"
        cpp_file = root / "cache-cpp.dcp"
        body = cached.build()
        py_file.write_bytes(body)
        cpp_file.write_bytes(body)
        original = dcp.parse_dcp(body, py_file)
        first_load = dcp.load_profile(py_file)
        py_file.write_bytes(b"not a camera profile")
        second_load = dcp.load_profile(py_file)
        try:
            lines = probe_lines(args.probe, ["load-cache", hx(str(cpp_file))])
        except RuntimeError as exc:
            diffs.append(f"load-cache: probe failed: {exc}")
            lines = []
        if lines[:1] == ["RESULT"] and "PROFILE" in lines:
            first_block, next_index = parse_block(lines, 1)
            if next_index < len(lines) and lines[next_index] == "RESULT":
                second_block, _end = parse_block(lines, next_index + 1)
                # The probe loaded a second copy of the same bytes. Paths differ on purpose.
                compare_profile(diffs, "load-cache-1", dcp, None, first_load, first_block, False, False)
                compare_profile(diffs, "load-cache-2", dcp, None, second_load, second_block, False, False)
                if not same_path(cpp_file, first_block["path"]) or first_block["path"] != second_block["path"]:
                    diffs.append("load-cache: probe path is not the file that was loaded")
                if first_load.name != original.name or second_load.name != original.name:
                    diffs.append("load-cache: desktop cache did not keep the first profile")
            else:
                diffs.append("load-cache: probe missing second result")
        elif lines:
            diffs.append(f"load-cache: bad probe output {lines[:3]}")

    return print_total(diffs)


if __name__ == "__main__":
    raise SystemExit(main())
