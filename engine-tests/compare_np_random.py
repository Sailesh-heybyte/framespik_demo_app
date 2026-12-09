"""Compare NumPy 2.4.4 default_rng draws with the edit-np-random probe.

The specification is NumPy itself (numpy.random.default_rng), which is what
grade.py, local_ops.py and the editing tests call. Each of five seeds draws
100000 values from a fresh generator. Float64 draws are compared bit for bit:
this stream is specified as bit-exact, including the ziggurat.

    python engine-tests/compare_np_random.py --desktop <django> --probe <fpk_probe>
"""

from __future__ import annotations

import tempfile
from pathlib import Path

import numpy as np

from edit_compare_common import le_hex, make_parser, print_total, require_probe, run_probe, setup_desktop

DRAWS = 100_000
SEEDS = (0, 1, 3, 7, 20251)


def _width(dtype) -> int:
    return int(np.dtype(dtype).itemsize) * 2


def _first_index(expect: str, got: str, width: int):
    limit = min(len(expect), len(got)) // width
    for index in range(limit):
        start = index * width
        if expect[start : start + width] != got[start : start + width]:
            return index
    if len(expect) != len(got):
        return limit
    return None


def check_hex(diffs: list[str], name: str, values, path: Path, dtype) -> None:
    if not path.is_file():
        diffs.append(f"{name}: probe file missing ({path.name})")
        return
    got = path.read_text(encoding="ascii").strip()
    expect = le_hex(values, dtype)
    if got == expect:
        return
    index = _first_index(expect, got, _width(dtype))
    diffs.append(f"{name}: bits differ (first index {index}, hex {len(got)} vs {len(expect)})")


def reference(seed: int) -> dict[str, np.ndarray]:
    out = {}
    out["random_f64.hex"] = np.random.default_rng(seed).random(DRAWS)
    out["random_f32.hex"] = np.random.default_rng(seed).random(DRAWS, dtype=np.float32)
    out["normal_f64.hex"] = np.random.default_rng(seed).normal(size=DRAWS)
    out["normal_3_2p5_f64.hex"] = np.random.default_rng(seed).normal(3.0, 2.5, size=DRAWS)
    out["standard_normal_f32.hex"] = np.random.default_rng(seed).standard_normal(DRAWS, dtype=np.float32)
    out["integers_i64_0_2p48.hex"] = np.random.default_rng(seed).integers(0, 2**48, size=DRAWS)
    out["integers_i64_0_1000003.hex"] = np.random.default_rng(seed).integers(0, 1000003, size=DRAWS)
    out["integers_u8_0_255.hex"] = np.random.default_rng(seed).integers(0, 255, size=DRAWS, dtype=np.uint8)
    out["integers_u8_0_256.hex"] = np.random.default_rng(seed).integers(0, 256, size=DRAWS, dtype=np.uint8)
    out["integers_i64_m20_30.hex"] = np.random.default_rng(seed).integers(-20, 30, size=DRAWS)
    out["integers_i64_0_10_closed.hex"] = np.random.default_rng(seed).integers(0, 10, size=DRAWS, endpoint=True)
    out["integers_u16_0_1000.hex"] = np.random.default_rng(seed).integers(0, 1000, size=DRAWS, dtype=np.uint16)
    out["integers_i32_m1000_5000.hex"] = np.random.default_rng(seed).integers(-1000, 5000, size=DRAWS, dtype=np.int32)
    out["integers_i8_m3_5.hex"] = np.random.default_rng(seed).integers(-3, 5, size=DRAWS, dtype=np.int8)
    return out


def check_coupled(diffs: list[str], seed: int, path: Path) -> None:
    name = f"seed {seed} coupled"
    if not path.is_file():
        diffs.append(f"{name}: probe file missing")
        return
    rng = np.random.default_rng(seed)
    sections = [
        ("f64", 1000, rng.random(1000)),
        ("i64", 100, rng.integers(4, 5, size=100)),
        ("f64", 1000, rng.normal(size=1000)),
        ("u8", 100, rng.integers(0, 255, size=100, dtype=np.uint8)),
        ("f64", 1000, rng.random(1000)),
    ]
    lines = path.read_text(encoding="ascii").splitlines()
    if len(lines) != 10:
        diffs.append(f"{name}: expected 10 lines, got {len(lines)}")
        return
    for index, (tag, count, values) in enumerate(sections):
        header = lines[index * 2]
        body = lines[index * 2 + 1]
        if header != f"{tag} {count}":
            diffs.append(f"{name}: header {header!r}")
            return
        dtype = values.dtype
        expect = le_hex(values, dtype)
        if body != expect:
            where = _first_index(expect, body, _width(dtype))
            diffs.append(f"{name} {tag}: bits differ (first index {where})")


def main() -> int:
    parser = make_parser("NumPy default_rng against the edit-np-random probe")
    args = parser.parse_args()
    missing = require_probe(args.probe)
    if missing is not None:
        return missing
    setup_desktop(args.desktop)

    diffs: list[str] = []
    with tempfile.TemporaryDirectory(prefix="np_random_") as folder:
        out = Path(folder)
        text = run_probe(args.probe, ["edit-np-random", str(out)])
        if "draws=100000" not in text or "seeds=0,1,3,7,20251" not in text:
            diffs.append(f"probe stdout: {text.strip()!r}")
        for seed in SEEDS:
            made = reference(seed)
            for filename, values in made.items():
                check_hex(diffs, f"seed {seed} {filename}", values, out / f"{seed}_{filename}", values.dtype)
            check_coupled(diffs, seed, out / f"{seed}_coupled.txt")
    return print_total(diffs)


if __name__ == "__main__":
    raise SystemExit(main())
