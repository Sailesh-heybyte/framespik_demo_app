"""Desktop json/repr/round/median against the edit-pyjson probe.

10 000 float64 values (edge values, then PCG64 bit patterns) and 50 dicts.
Each float is repr, round, round(ndigits) and json.dumps. Each dict is
json.dumps with the default arguments. Extra records cover median, indent,
sort_keys, ensure_ascii and allow_nan.

    python engine-tests/compare_pyjson.py --desktop <django> --probe <fpk_probe>
"""

from __future__ import annotations

import json
import math
import random
import statistics
import struct
import tempfile
from pathlib import Path

import numpy as np

from edit_compare_common import make_parser, print_total, require_probe, run_probe, setup_desktop

SEP = "\x1f"


def le_hex(value: float) -> str:
    return struct.pack("<d", float(value)).hex()


def err_text(exc: BaseException) -> str:
    return f"ERR:{type(exc).__name__}: {exc}"


def enc(value) -> bytes:
    if value is None:
        return b"n"
    if value is True:
        return b"t"
    if value is False:
        return b"f"
    if isinstance(value, int) and not isinstance(value, bool):
        body = str(value).encode("ascii")
        return b"i" + str(len(body)).encode("ascii") + b":" + body
    if isinstance(value, float):
        return b"d" + le_hex(value).encode("ascii")
    if isinstance(value, str):
        raw = value.encode("utf-8")
        return b"s" + str(len(raw)).encode("ascii") + b":" + raw
    if isinstance(value, list):
        parts = b"".join(enc(item) for item in value)
        return b"a" + str(len(value)).encode("ascii") + b":" + parts
    if isinstance(value, dict):
        parts = b"".join(enc(key) + enc(item) for key, item in value.items())
        return b"o" + str(len(value)).encode("ascii") + b":" + parts
    raise TypeError(type(value).__name__)


def float_expect(value: float, ndigits: int) -> str:
    try:
        rounded = str(round(value))
    except Exception as exc:
        rounded = err_text(exc)
    try:
        rounded_n = repr(round(value, int(ndigits)))
    except Exception as exc:
        rounded_n = err_text(exc)
    return SEP.join((repr(value), rounded, rounded_n, json.dumps(value)))


def median_expect(values: list[float]) -> str:
    try:
        return repr(statistics.median(values))
    except Exception as exc:
        return err_text(exc)


def dumps_expect(value, indent, sort_keys: bool, ensure_ascii: bool, allow_nan: bool) -> str:
    kwargs = {
        "sort_keys": sort_keys,
        "ensure_ascii": ensure_ascii,
        "allow_nan": allow_nan,
    }
    if indent >= 0:
        kwargs["indent"] = indent
    try:
        return json.dumps(value, **kwargs)
    except Exception as exc:
        return err_text(exc)


def j_line(value, indent: int = -1, sort_keys: int = 0, ensure_ascii: int = 1, allow_nan: int = 1) -> bytes:
    head = f"J {indent} {sort_keys} {ensure_ascii} {allow_nan} ".encode("ascii")
    return head + enc(value) + b"\n"


def edge_pairs() -> list[tuple[float, int]]:
    biggest = float(np.finfo(np.float64).max)
    tiny = float(np.finfo(np.float64).tiny)
    values = [
        0.0,
        -0.0,
        0.1,
        0.3,
        1.0,
        -1.0,
        10.0,
        1e16,
        1e-4,
        1e-5,
        2e16 + 8,
        5e-324,
        -5e-324,
        biggest,
        tiny,
        float("nan"),
        float("inf"),
        float("-inf"),
        0.5,
        1.5,
        2.5,
        -0.5,
        -1.5,
        -2.5,
        float(2**52),
        float(2**53),
        1.0 + float(np.finfo(np.float64).eps),
        2.675,
        -0.1,
        12345.0,
        125.0,
        35.0,
        1e308,
        9.9e307,
        1e307,
    ]
    nds = [0, 1, 2, 4, -1, -2, 17, -308, 323, 324, -309, 10, -10, -307, -303, 6]
    pairs = [(value, nds[index % len(nds)]) for index, value in enumerate(values)]
    pairs.append((biggest, -308))
    pairs.append((biggest, -303))
    pairs.append((-0.1, 0))
    pairs.append((125.0, -1))
    pairs.append((35.0, -1))
    pairs.append((12345.0, -2))
    return pairs


def build_dicts(finite: list[float]) -> list[dict]:
    rows: list[dict] = [
        {},
        {"b": 1, "a": 2},
        {"n": None, "t": True, "f": False},
        {"i": 1, "x": 1.0, "z": -0.0},
        {"s": "a\"b\\c\n\t\u0001"},
        {"u": "café", "e": "😀"},
        {"nested": {"b": [1, 1.0, None], "a": []}},
        {1: "a", "b": 2, 1.5: "c"},
        {True: 1, None: 2, False: 3},
        {"nan": float("nan"), "inf": float("inf"), "ninf": float("-inf")},
        {"big": 10**30, "neg": -(10**20)},
        {"slash": "a/b", "empty": "", "space": " "},
    ]
    picker = random.Random(44)
    pool = finite[:500] if finite else [0.0]
    while len(rows) < 50:
        index = len(rows)
        row: dict = {}
        for key_i in range(picker.randint(0, 6)):
            key = f"k{index}_{key_i}_{picker.choice(['b', 'a', 'm', 'z'])}"
            kind = picker.randrange(6)
            if kind == 0:
                row[key] = None
            elif kind == 1:
                row[key] = picker.choice([True, False])
            elif kind == 2:
                row[key] = picker.randint(-1000, 1000)
            elif kind == 3:
                row[key] = float(picker.choice(pool))
            elif kind == 4:
                row[key] = picker.choice(["", "x", "a/b", "café", "line\n", 'q"q'])
            else:
                row[key] = [picker.randint(0, 5), 1.0, None]
        rows.append(row)
    return rows


def build_medians(values: list[float]) -> list[list[float]]:
    finite = [value for value in values if math.isfinite(value)]
    groups: list[list[float]] = [
        [],
        [-0.0],
        [-0.0, -0.0],
        [-0.0, 0.0, -0.0],
        [0.0, -0.0],
        [1.0],
        [1.0, 3.0],
        [float("inf"), 1.0, float("-inf")],
        [5e-324, -5e-324, 0.0],
    ]
    picker = random.Random(45)
    if not finite:
        finite = [0.0]
    while len(groups) < 200:
        count = picker.randint(1, 11)
        start = picker.randrange(len(finite))
        groups.append([finite[(start + offset) % len(finite)] for offset in range(count)])
    return groups


def option_cases() -> list[tuple[object, int, int, int, int]]:
    nested = {"z": 1, "a": {"m": 1, "b": 2}}
    return [
        ({"b": 1, "a": [2, 3]}, 2, 0, 1, 1),
        (nested, 1, 1, 1, 1),
        ({"b": 1, "a": 2}, -1, 1, 1, 1),
        ({"a": "café"}, -1, 0, 0, 1),
        ({"e": "😀"}, -1, 0, 1, 1),
        (float("nan"), -1, 0, 1, 0),
        (float("inf"), -1, 0, 1, 0),
        (float("-inf"), -1, 0, 1, 0),
        ([1, [2]], 2, 0, 1, 1),
        ([1, 2], 0, 0, 1, 1),
    ]


def read_records(blob: bytes, count: int) -> list[str]:
    records = []
    index = 0
    for _ in range(count):
        end = blob.index(b"\n", index)
        length = int(blob[index:end])
        index = end + 1
        payload = blob[index : index + length]
        index += length
        if blob[index : index + 1] != b"\n":
            raise RuntimeError("probe record is missing its newline")
        index += 1
        records.append(payload.decode("utf-8"))
    if index != len(blob) and blob[index:] not in (b"", b"\n"):
        raise RuntimeError("probe output has trailing bytes")
    return records


def main() -> int:
    parser = make_parser("Compare Python repr, round, json.dumps and median with the pyjson probe.")
    args = parser.parse_args()
    setup_desktop(args.desktop)
    missing = require_probe(args.probe)
    if missing is not None:
        return missing

    rng = np.random.Generator(np.random.PCG64(44))
    words = rng.integers(0, 2**32, size=(10000, 2), dtype=np.uint64)
    bits = words[:, 0] | (words[:, 1] << np.uint64(32))
    values = np.empty(10000, dtype="<f8")
    values.view("<u8")[:] = bits.astype("<u8")
    py_values = [float(item) for item in values.tolist()]
    ndigits = [int(item) for item in rng.integers(-330, 331, size=10000)]
    for index, (value, nd) in enumerate(edge_pairs()):
        py_values[index] = value
        ndigits[index] = nd

    finite = [value for value in py_values if math.isfinite(value)]
    dicts = build_dicts(finite)
    medians = build_medians(py_values)
    options = option_cases()

    chunks = []
    expected = []
    for value, nd in zip(py_values, ndigits):
        chunks.append(f"F {le_hex(value)} {nd}\n".encode("ascii"))
        expected.append(float_expect(value, nd))
    for group in medians:
        body = " ".join(le_hex(value) for value in group)
        line = "M\n" if not body else f"M {body}\n"
        chunks.append(line.encode("ascii"))
        expected.append(median_expect(group))
    for row in dicts:
        chunks.append(j_line(row))
        expected.append(dumps_expect(row, -1, False, True, True))
    for value, indent, sort_keys, ensure_ascii, allow_nan in options:
        chunks.append(j_line(value, indent, sort_keys, ensure_ascii, allow_nan))
        expected.append(dumps_expect(value, indent, bool(sort_keys), bool(ensure_ascii), bool(allow_nan)))

    diffs: list[str] = []
    with tempfile.TemporaryDirectory(prefix="pyjson-") as folder:
        root = Path(folder)
        src = root / "in.bin"
        dst = root / "out.bin"
        src.write_bytes(b"".join(chunks))
        try:
            run_probe(args.probe, ["edit-pyjson", "batch", str(src), str(dst)])
            got = read_records(dst.read_bytes(), len(expected))
        except (RuntimeError, OSError, ValueError) as exc:
            print(exc)
            print("TOTAL differences: NOT RUN")
            print("op: probe failed")
            return 2
    if len(got) != len(expected):
        diffs.append(f"record count {len(got)} != {len(expected)}")
    for index, (left, right) in enumerate(zip(got, expected)):
        if left == right:
            continue
        kind = "F" if index < 10000 else "M" if index < 10200 else "J"
        diffs.append(f"{kind} {index}: desktop {right!r} probe {left!r}")
    return print_total(diffs)


if __name__ == "__main__":
    raise SystemExit(main())
