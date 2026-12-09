"""Shared helpers for a desktop-vs-probe editing compare.

Each compare script builds a parser with ``make_parser()``, calls
``setup_desktop(args.desktop)`` before importing photoCulling, runs the probe
with ``run_probe``, and finishes with ``print_total``.

``setup_desktop`` stubs ``django.conf.settings`` so
``edit_profiles.imported_root`` can import ``utility.paths.app_data`` without
a configured Django project.

Pixel rule for uint8 images: identical, or a maximum difference of 1 on
strictly fewer than 0.1% of pixels, with the operation named. A difference of
2 or more fails. Float32 tables are bit-exact. Float64 values use a relative
tolerance of 1e-12.

A ``.px`` file written for these compares is ``<height> <width> <channels> <dtype>``
then packed row-major bytes. ``dtype`` is ``u8``, ``f32``, or ``f64``.
"""

from __future__ import annotations

import argparse
import struct
import subprocess
import sys
import types
from pathlib import Path

import numpy as np

REL_F64 = 1e-12
PIXEL_FRACTION = 0.001

IMAGE_SUFFIXES = {
    ".jpg",
    ".jpeg",
    ".png",
    ".tif",
    ".tiff",
    ".cr3",
    ".dng",
    ".nef",
    ".arw",
    ".rw2",
    ".orf",
    ".raf",
}

_DTYPE = {"u8": np.uint8, "f32": np.float32, "f64": np.float64}
_DTYPE_NAME = {np.dtype(np.uint8): "u8", np.dtype(np.float32): "f32", np.dtype(np.float64): "f64"}


def make_parser(description: str = "") -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(description=description)
    parser.add_argument("--desktop", type=Path, required=True)
    parser.add_argument("--probe", required=True)
    parser.add_argument("--photos", type=Path)
    parser.add_argument("--presets", type=Path)
    parser.add_argument("--models", type=Path)
    return parser


def stub_django_settings(base_dir: Path) -> None:
    """Make ``from django.conf import settings`` succeed and expose BASE_DIR."""
    settings = types.SimpleNamespace(BASE_DIR=Path(base_dir), DEBUG=False)
    conf = sys.modules.get("django.conf")
    if conf is not None:
        conf.settings = settings
        return
    django_mod = sys.modules.get("django")
    if django_mod is None:
        django_mod = types.ModuleType("django")
        django_mod.__path__ = []
        sys.modules["django"] = django_mod
    conf = types.ModuleType("django.conf")
    conf.settings = settings
    django_mod.conf = conf
    sys.modules["django.conf"] = conf


def setup_desktop(desktop: Path) -> Path:
    """Put the desktop tree on ``sys.path`` and install the Django settings stub."""
    desktop = Path(desktop)
    stub_django_settings(desktop)
    root = str(desktop)
    if root not in sys.path:
        sys.path.insert(0, root)
    return desktop


def not_run(reason: str) -> int:
    print("TOTAL differences: NOT RUN")
    print(f"op: {reason}")
    return 2


def require_probe(probe) -> int | None:
    """None when the probe binary exists. Otherwise the NOT RUN exit code."""
    if Path(probe).is_file():
        return None
    return not_run(f"probe is missing ({probe})")


def run_probe(probe, args: list[str], *, text: bool = True):
    """Run ``fpk_probe``. stdout is text unless ``text`` is false. Raises on a non-zero exit."""
    done = subprocess.run([str(probe), *args], capture_output=True, text=text)
    if done.returncode != 0:
        err = done.stderr
        if isinstance(err, bytes):
            err = err.decode("utf-8", "replace")
        raise RuntimeError((err or "").strip() or f"probe exited {done.returncode}")
    return done.stdout


def iter_photos(path: Path):
    """The path itself when it is a file, else the image files directly inside it."""
    path = Path(path)
    if path.is_file():
        yield path
        return
    if not path.is_dir():
        return
    for child in sorted(path.iterdir()):
        if child.is_file() and child.suffix.lower() in IMAGE_SUFFIXES:
            yield child


def float32_bits(value) -> str:
    return struct.pack("<f", np.float32(value)).hex()


def float64_bits(value) -> str:
    return struct.pack("<d", np.float64(value)).hex()


def le_hex(array, dtype) -> str:
    """Little-endian hex of every element, the same order as ``struct.pack``."""
    flat = np.ascontiguousarray(np.asarray(array, dtype=dtype).reshape(-1))
    if sys.byteorder != "little":
        flat = flat.byteswap()
    return flat.tobytes().hex()


def same_f32(desk, phone) -> bool:
    left = desk if isinstance(desk, str) else le_hex(desk, np.float32)
    right = phone if isinstance(phone, str) else le_hex(phone, np.float32)
    return left == right


def same_f64(desk, phone, rel: float = REL_F64) -> bool:
    left = np.asarray(desk, dtype=np.float64)
    right = np.asarray(phone, dtype=np.float64)
    if left.shape != right.shape:
        return False
    return bool(np.all(np.isclose(left, right, rtol=rel, atol=0.0, equal_nan=False)))


def check_f32(diffs: list[str], name: str, desk, phone) -> None:
    if not same_f32(desk, phone):
        diffs.append(f"{name}: float32 bits differ")


def check_f64(diffs: list[str], name: str, desk, phone, rel: float = REL_F64) -> None:
    left = np.asarray(desk, dtype=np.float64)
    right = np.asarray(phone, dtype=np.float64)
    if left.shape != right.shape:
        diffs.append(f"{name}: shape {tuple(left.shape)} != {tuple(right.shape)}")
        return
    if left.size == 0 or bool(np.all(np.isclose(left, right, rtol=rel, atol=0.0, equal_nan=False))):
        return
    scale = np.maximum(np.maximum(np.abs(left), np.abs(right)), 1e-300)
    worst = float(np.nanmax(np.abs(left - right) / scale))
    diffs.append(f"{name}: float64 relative {worst} > {rel}")


def check_pixels(diffs: list[str], name: str, desk, phone, op: str) -> None:
    """Append a difference unless the uint8 images match the pixel rule.

    An allowed ±1 is printed with ``op`` and is not counted.
    """
    left = np.asarray(desk)
    right = np.asarray(phone)
    if left.shape != right.shape:
        diffs.append(f"{name}: shape {left.shape} != {right.shape}, op: {op}")
        return
    if left.dtype != np.uint8 or right.dtype != np.uint8:
        diffs.append(f"{name}: pixel compare is uint8, got {left.dtype} and {right.dtype}, op: {op}")
        return
    if left.size == 0:
        return
    delta = np.abs(left.astype(np.int16) - right.astype(np.int16))
    max_diff = int(delta.max())
    if max_diff == 0:
        return
    n_diff = int(np.count_nonzero(delta))
    fraction = n_diff / left.size
    pct = fraction * 100.0
    if max_diff == 1 and fraction < PIXEL_FRACTION:
        print(f"{name}: ±1 on {n_diff} pixels ({pct:.6f}%), op: {op}")
        return
    diffs.append(f"{name}: max {max_diff}, {n_diff} pixels ({pct:.6f}%), op: {op}")


def print_total(diffs: list[str]) -> int:
    for row in diffs:
        print(row)
    print(f"TOTAL differences: {len(diffs)}")
    return 0


def read_px(path: Path) -> np.ndarray:
    """Read a probe ``.px`` file: height, width, channels, dtype, then raw bytes."""
    data = Path(path).read_bytes()
    head, _, body = data.partition(b"\n")
    parts = head.split()
    if len(parts) != 4:
        raise ValueError(f"{path} px header wants h w c dtype, got {head!r}")
    height, width, channels = (int(part) for part in parts[:3])
    name = parts[3].decode("ascii")
    if name not in _DTYPE:
        raise ValueError(f"{path} px dtype {name}")
    array = np.frombuffer(body, dtype=_DTYPE[name])
    if channels == 1:
        return array.reshape(height, width).copy()
    return array.reshape(height, width, channels).copy()


def write_px(path: Path, array: np.ndarray) -> None:
    """Write ``array`` in the probe ``.px`` layout. 2D is one channel."""
    values = np.asarray(array)
    dtype = _DTYPE_NAME.get(values.dtype)
    if dtype is None:
        raise ValueError(f"px dtype {values.dtype} is not u8, f32, or f64")
    if values.ndim == 2:
        height, width = values.shape
        channels = 1
    elif values.ndim == 3:
        height, width, channels = values.shape
    else:
        raise ValueError(f"px array ndim {values.ndim}")
    packed = np.ascontiguousarray(values)
    path = Path(path)
    with path.open("wb") as handle:
        handle.write(f"{height} {width} {channels} {dtype}\n".encode("ascii"))
        handle.write(packed.tobytes())
