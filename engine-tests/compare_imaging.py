"""Stage 4.1 check: the phone's imaging code against the desktop's, on the same inputs.

Runs the desktop's own Python (photoCulling v5.0.3, with its pinned numpy, Pillow,
OpenCV and rawpy) and the phone engine's host build (fpk_probe), and reports every
difference. Pixels must match exactly; numbers must match bit for bit unless a check
says otherwise.

    python compare_imaging.py --desktop <desktop>/resources/django --probe <fpk_probe> [--photos DIR]
"""

from __future__ import annotations

import argparse
import io
import json
import os
import random
import subprocess
import sys
import tempfile
from pathlib import Path

import numpy as np
from PIL import Image, ImageCms

FILTERS = {
    'box': Image.Resampling.BOX,
    'bilinear': Image.Resampling.BILINEAR,
    'hamming': Image.Resampling.HAMMING,
    'bicubic': Image.Resampling.BICUBIC,
    'lanczos': Image.Resampling.LANCZOS,
}
TRANSPOSES = [
    Image.Transpose.FLIP_LEFT_RIGHT,
    Image.Transpose.FLIP_TOP_BOTTOM,
    Image.Transpose.ROTATE_90,
    Image.Transpose.ROTATE_180,
    Image.Transpose.ROTATE_270,
    Image.Transpose.TRANSPOSE,
    Image.Transpose.TRANSVERSE,
]


class Report:
    def __init__(self) -> None:
        self.passed = 0
        self.failed: list[str] = []

    def check(self, name: str, ok: bool, detail: str = '') -> None:
        if ok:
            self.passed += 1
        else:
            self.failed.append(f'{name}: {detail}')
            print(f'  FAIL {name}: {detail}')

    def summary(self) -> int:
        print(f'\n{self.passed} passed, {len(self.failed)} failed')
        return 1 if self.failed else 0


def write_px(path: Path, array: np.ndarray) -> None:
    channels = 1 if array.ndim == 2 else array.shape[2]
    with open(path, 'wb') as handle:
        handle.write(f'{array.shape[1]} {array.shape[0]} {channels}\n'.encode())
        handle.write(np.ascontiguousarray(array, dtype=np.uint8).tobytes())


def read_px(path: Path) -> np.ndarray:
    data = path.read_bytes()
    head, _, body = data.partition(b'\n')
    width, height, channels = (int(x) for x in head.split())
    array = np.frombuffer(body, dtype=np.uint8)
    return array.reshape(height, width) if channels == 1 else array.reshape(height, width, channels)


def same_pixels(report: Report, name: str, ours: np.ndarray, theirs: np.ndarray) -> None:
    if ours.shape != theirs.shape:
        report.check(name, False, f'shape {ours.shape} vs desktop {theirs.shape}')
        return
    diff = np.abs(ours.astype(np.int16) - theirs.astype(np.int16))
    report.check(name, int(diff.max()) == 0, f'max diff {int(diff.max())}, {int((diff > 0).sum())} values differ')


def probe(args: argparse.Namespace, *parts: str) -> str:
    result = subprocess.run([args.probe, *map(str, parts)], capture_output=True, text=True)
    if result.returncode != 0:
        raise RuntimeError(result.stderr.strip())
    return result.stdout.strip()


def hexfloat(value: float) -> str:
    return float(value).hex()


def same_float(a: str, b: float) -> bool:
    return float.fromhex(a) == float(b)


# ---------------------------------------------------------------- numpy sums

def check_numpy(args, report: Report, work: Path) -> None:
    print('numpy sums')
    rng = np.random.default_rng(7)
    for n in [1, 5, 7, 8, 9, 63, 64, 127, 128, 129, 1000, 8191, 8192, 8193, 20000, 1400 * 933, 2048 * 1365]:
        values = rng.normal(0, 1000, n)
        path = work / 'v.f64'
        values.astype(np.float64).tofile(path)
        s, m, v = probe(args, 'sum', path).split()
        report.check(f'float64 sum n={n}', same_float(s, values.sum()), f'{float.fromhex(s)!r} vs {values.sum()!r}')
        report.check(f'float64 mean n={n}', same_float(m, values.mean()), f'{float.fromhex(m)!r} vs {values.mean()!r}')
        report.check(f'float64 var n={n}', same_float(v, values.var()), f'{float.fromhex(v)!r} vs {values.var()!r}')
        u8 = rng.integers(0, 256, n, dtype=np.uint8)
        u8.tofile(work / 'v.u8')
        m, sd = probe(args, 'sumu8', work / 'v.u8').split()
        report.check(f'uint8 mean n={n}', same_float(m, u8.mean()), f'{float.fromhex(m)!r} vs {u8.mean()!r}')
        report.check(f'uint8 std n={n}', same_float(sd, u8.std()), f'{float.fromhex(sd)!r} vs {u8.std()!r}')


# ---------------------------------------------------------------- Pillow geometry

def check_geometry(args, report: Report, work: Path) -> None:
    print('Pillow resize / reduce / thumbnail / transpose / convert')
    rng = np.random.default_rng(11)
    shapes = [(37, 53), (480, 640), (1080, 1616), (933, 1400), (4000, 6000), (1365, 2048), (7, 900)]
    for height, width in shapes:
        rgb = rng.integers(0, 256, (height, width, 3), dtype=np.uint8)
        # Smooth content too: noise alone hides rounding differences less well than gradients.
        yy, xx = np.mgrid[0:height, 0:width]
        rgb[..., 1] = ((xx * 255) // max(1, width - 1)).astype(np.uint8)
        src = work / 'src.px'
        write_px(src, rgb)
        image = Image.fromarray(rgb, 'RGB')
        targets = [(max(1, width // 3), max(1, height // 3)), (max(1, width // 2) + 1, max(1, height // 5) + 3), (width + 13, height + 7)]
        for name, flt in FILTERS.items():
            for tw, th in targets:
                for gap in (0.0, 2.0, 3.0):
                    out = work / 'out.px'
                    probe(args, 'resize', src, tw, th, name, gap, out)
                    theirs = np.asarray(image.resize((tw, th), flt, reducing_gap=gap or None))
                    same_pixels(report, f'resize {width}x{height}->{tw}x{th} {name} gap={gap}', read_px(out), theirs)
        for fx, fy in [(2, 2), (3, 3), (4, 4), (5, 5), (2, 1), (1, 3), (7, 6)]:
            out = work / 'out.px'
            probe(args, 'reduce', src, fx, fy, out)
            same_pixels(report, f'reduce {width}x{height} by {fx}x{fy}', read_px(out), np.asarray(image.reduce((fx, fy))))
        for box in [(1400, 1400), (2048, 2048), (420, 420), (800, 300)]:
            out = work / 'out.px'
            probe(args, 'thumbnail', src, box[0], box[1], 'bilinear', out)
            theirs = image.copy()
            theirs.thumbnail(box, Image.Resampling.BILINEAR)
            same_pixels(report, f'thumbnail {width}x{height} into {box}', read_px(out), np.asarray(theirs))
        for index, op in enumerate(TRANSPOSES):
            out = work / 'out.px'
            probe(args, 'transpose', src, index, out)
            same_pixels(report, f'transpose {width}x{height} {op.name}', read_px(out), np.asarray(image.transpose(op)))
        out = work / 'out.px'
        probe(args, 'gray', src, out)
        same_pixels(report, f'convert L {width}x{height}', read_px(out), np.asarray(image.convert('L')))


# ---------------------------------------------------------------- JPEG files

def exif_with_orientation(value: int) -> bytes:
    exif = Image.Exif()
    exif[0x0112] = value
    exif[0x010F] = 'SONY'
    exif[0x0110] = 'ILCE-7M4'
    return exif.tobytes()


def make_jpegs(work: Path) -> list[Path]:
    rng = np.random.default_rng(3)
    files: list[Path] = []

    def photo(height: int, width: int) -> Image.Image:
        yy, xx = np.mgrid[0:height, 0:width].astype(np.float32)
        base = np.stack([
            128 + 100 * np.sin(xx / 37.0) * np.cos(yy / 53.0),
            128 + 90 * np.cos(xx / 71.0 + yy / 29.0),
            (xx + yy) % 256,
        ], axis=2)
        base += rng.normal(0, 12, base.shape)
        return Image.fromarray(np.clip(base, 0, 255).astype(np.uint8), 'RGB')

    adobe = Path('/usr/share/color/icc/compatibleWithAdobeRGB1998.icc')
    srgb_icc = ImageCms.ImageCmsProfile(ImageCms.createProfile('sRGB')).tobytes()
    cases = [
        ('a74-landscape', (4672, 7008), {}, 1),
        ('a74-portrait', (4672, 7008), {}, 6),
        ('orient-3', (1200, 1800), {}, 3),
        ('orient-8', (1200, 1800), {}, 8),
        ('orient-2', (900, 1600), {}, 2),
        ('orient-5', (900, 1600), {}, 5),
        ('orient-7', (900, 1600), {}, 7),
        ('orient-4', (900, 1600), {}, 4),
        ('small', (600, 900), {}, 1),
        ('odd-size', (1001, 1333), {'subsampling': 0}, 1),
        ('progressive', (2000, 3000), {'progressive': True}, 6),
        ('q95-444', (2400, 3600), {'quality': 95, 'subsampling': 0}, 1),
        ('srgb-tagged', (1600, 2400), {'icc_profile': srgb_icc}, 6),
    ]
    if adobe.exists():
        cases.append(('adobe-rgb', (1600, 2400), {'icc_profile': adobe.read_bytes()}, 1))
        cases.append(('adobe-rgb-portrait', (1600, 2400), {'icc_profile': adobe.read_bytes()}, 6))
    for name, (h, w), options, orientation in cases:
        path = work / f'{name}.jpg'
        photo(h, w).save(path, 'JPEG', quality=options.pop('quality', 90), exif=exif_with_orientation(orientation), **options)
        files.append(path)
    gray = work / 'gray.jpg'
    photo(1200, 1800).convert('L').save(gray, 'JPEG', quality=90, exif=exif_with_orientation(6))
    files.append(gray)
    cmyk = work / 'cmyk.jpg'
    photo(800, 1200).convert('CMYK').save(cmyk, 'JPEG', quality=90)
    files.append(cmyk)
    from PIL.TiffImagePlugin import IFDRational

    for name, stamp, subsec, light in [
        ('DSC01234.JPG', '2026:12:03 14:05:09', '45', 4),
        ('DSC01235.jpg', '2026:12:03 14:05:09', '123', 11),
        ('IMG_0007.jpeg', '2026-02-29 23:59:59', None, None),
        ('bad-date.jpg', '2026:13:40 25:61:00', '9', 99),
    ]:
        exif = Image.Exif()
        exif[0x010F] = 'SONY\x00 '
        exif[0x0110] = '  ILCE-7M4'
        exif[0x0112] = 1
        exif[0x0132] = '2026:12:03 14:05:10'
        ifd = exif.get_ifd(0x8769)
        ifd[0x9003] = stamp
        if subsec is not None:
            ifd[0x9291] = subsec
        ifd[0x829A] = IFDRational(1, 250)
        ifd[0x829D] = IFDRational(28, 10)
        ifd[0x8827] = 3200
        ifd[0x920A] = IFDRational(85, 1)
        ifd[0x9204] = IFDRational(-7, 10)
        ifd[0xA002] = 7008
        ifd[0xA003] = 4672
        if light is not None:
            ifd[0x9208] = light
        path = work / name
        photo(900, 1350).save(path, 'JPEG', quality=90, exif=exif.tobytes())
        files.append(path)
    xmp = work / 'xmp-orientation.jpg'
    photo(900, 1600).save(xmp, 'JPEG', quality=90, xmp=b'<x:xmpmeta><rdf:Description tiff:Orientation="6"/></x:xmpmeta>')
    files.append(xmp)
    return files


def check_files(args, report: Report, files: list[Path], work: Path) -> None:
    sys.path.insert(0, str(args.desktop))
    from photoCulling.services.cullGrade.imaging import decode, hashes, open_image

    for path in files:
        print(f'file {path.name}')
        try:
            theirs_open = np.asarray(open_image.open_rgb(path, None))
        except Exception as error:  # noqa: BLE001 - the desktop refusing a file is a result too
            theirs_open = error
        out = work / 'o.px'
        try:
            probe(args, 'open', path, 0, out)
            ours_open = read_px(out)
        except RuntimeError as error:
            ours_open = error
        if isinstance(theirs_open, Exception) or isinstance(ours_open, Exception):
            report.check(f'{path.name} open_rgb', isinstance(theirs_open, Exception) and isinstance(ours_open, Exception),
                         f'desktop: {theirs_open!r:.80}, phone: {ours_open!r:.80}')
            continue
        same_pixels(report, f'{path.name} open_rgb', ours_open, theirs_open)

        probe(args, 'thumb', path, 1400, out)
        same_pixels(report, f'{path.name} decode_thumb', read_px(out), decode.decode_thumb(path))

        out2 = work / 'd.px'
        kind = probe(args, 'analysis', path, out, out2)
        thumb, detect = decode.decode_for_analysis(path)
        same_pixels(report, f'{path.name} decode_for_analysis thumb', read_px(out), thumb)
        report.check(f'{path.name} decode_for_analysis detect present', (kind == 'detect') == (detect is not None), kind)
        if detect is not None and kind == 'detect':
            same_pixels(report, f'{path.name} decode_for_analysis detect', read_px(out2), detect)

        measured = json.loads(probe(args, 'measure', path))
        thumb = decode.decode_thumb(path)
        gray = decode.gray_u8(thumb)
        mean, std = decode.luma_stats(gray)
        lap = decode.laplacian_var(gray)
        report.check(f'{path.name} content_key', measured['contentKey'] == hashes.content_key(path), measured['contentKey'])
        report.check(f'{path.name} laplacian_var', same_float(measured['laplacian'], lap),
                     f"{float.fromhex(measured['laplacian'])!r} vs {lap!r}")
        report.check(f'{path.name} luma mean', same_float(measured['lumaMean'], mean), f"{float.fromhex(measured['lumaMean'])!r} vs {mean!r}")
        report.check(f'{path.name} luma std', same_float(measured['lumaStd'], std), f"{float.fromhex(measured['lumaStd'])!r} vs {std!r}")
        report.check(f'{path.name} ahash', int(measured['ahash']) == hashes.ahash64(gray), f"{measured['ahash']} vs {hashes.ahash64(gray)}")
        report.check(f'{path.name} dhash', int(measured['dhash']) == hashes.dhash64(gray), f"{measured['dhash']} vs {hashes.dhash64(gray)}")
        signature = hashes.color_signature(thumb)
        ours = [float.fromhex(x) for x in measured['signature']]
        report.check(f'{path.name} color_signature', ours == list(signature),
                     f'max diff {max(abs(a - b) for a, b in zip(ours, signature)):.3g}')


def check_extras(args, report: Report, files: list[Path], work: Path) -> None:
    """read_exif, the scene-embedding tensors, face chips and the orientation helpers."""
    from datetime import datetime

    from photoCulling.services.cullGrade.imaging import decode, embed, exif_read, face_crop, orientation, scan

    print('read_exif / embed / face chips / orientation')
    for path in files:
        ours = json.loads(probe(args, 'exif', path))
        theirs = exif_read.read_exif(path)
        for key, value in theirs.items():
            mine = ours[key]
            if isinstance(value, datetime):
                ok, shown = mine == value.isoformat(), value.isoformat()
            elif isinstance(value, float):
                ok, shown = mine is not None and float.fromhex(mine) == value, repr(value)
            elif value is None:
                ok, shown = mine is None, 'None'
            else:
                ok, shown = mine == value, repr(value)
            report.check(f'{path.name} read_exif {key}', ok, f'phone {mine!r}, desktop {shown}')
        report.check(f'{path.name} light source kelvin', ours['kelvin'] == exif_read._light_source_kelvin(path),
                     f"{ours['kelvin']} vs {exif_read._light_source_kelvin(path)}")
        report.check(f'{path.name} file_name_index', ours['index'] == scan.file_name_index(path), f"{ours['index']} vs {scan.file_name_index(path)}")
        report.check(f'{path.name} source_orientation', int(probe(args, 'sourceorient', path)) == orientation.source_orientation(path), '')

        tensor_path = work / 'pre.f32'
        width, height = (int(x) for x in probe(args, 'embedpre', path, tensor_path).split())
        theirs_tensor = embed.preprocess(decode.decode_thumb(path, max_edge=embed.LONG_EDGE * 2))
        mine_tensor = np.fromfile(tensor_path, dtype=np.float32).reshape(3, height, width)
        report.check(f'{path.name} embed preprocess', mine_tensor.shape == theirs_tensor.shape and np.array_equal(mine_tensor, theirs_tensor),
                     f'shape {mine_tensor.shape} vs {theirs_tensor.shape}')

        box = {'x': 0.31, 'y': 0.22, 'w': 0.12, 'h': 0.17}
        chip_px, chip_jpg = work / 'chip.px', work / 'chip.jpg'
        probe(args, 'facecrop', path, box['x'], box['y'], box['w'], box['h'], chip_px, chip_jpg)
        theirs_jpeg = face_crop.face_crop_jpeg(path, box)
        image = face_crop.open_rgb(path, max_edge=4000)
        report.check(f'{path.name} face chip JPEG bytes', chip_jpg.read_bytes() == theirs_jpeg,
                     f'{len(chip_jpg.read_bytes())} vs {len(theirs_jpeg)} bytes')

    rng = np.random.default_rng(5)
    for batch, tokens in [(1, 1 + 16 * 24), (3, 1 + 24 * 16), (8, 1 + 16 * 24)]:
        hidden = rng.normal(0, 2, (batch, tokens, embed.DIM)).astype(np.float32)
        hidden.tofile(work / 'hidden.f32')
        probe(args, 'embedpost', work / 'hidden.f32', batch, tokens, work / 'emb.f32')
        mine = np.fromfile(work / 'emb.f32', dtype=np.float32).reshape(batch, embed.embed_dim())

        class FakeSession:
            def run(self, names, feeds):
                return [hidden]

            def get_providers(self):
                return ['CPUExecutionProvider']

        saved = embed.load_session
        embed.load_session = lambda provider=None: FakeSession()
        try:
            theirs = embed.embed_batch([np.zeros((3, 4, 4), np.float32)] * batch)
        finally:
            embed.load_session = saved
        report.check(f'embed output batch={batch}', np.array_equal(mine, theirs),
                     f'max diff {float(np.abs(mine - theirs).max()):.3g}')

    table = probe(args, 'orient').splitlines()
    for line in table:
        kind, *numbers = line.split()
        numbers = [int(x) for x in numbers]
        if kind == 'c':
            exif_value, rotate, flip, mine = numbers
            theirs = orientation.compose_orientation(exif_value, rotate, bool(flip))
            report.check(f'compose_orientation{tuple(numbers[:3])}', mine == theirs, f'{mine} vs {theirs}')
        else:
            total, exif_value, rotate, flip = numbers
            theirs = orientation.split_orientation(total, exif_value)
            report.check(f'split_orientation({total}, {exif_value})', (rotate, bool(flip)) == theirs, f'{(rotate, flip)} vs {theirs}')


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument('--desktop', type=Path, required=True, help='desktop resources/django at v5.0.3')
    parser.add_argument('--probe', required=True)
    parser.add_argument('--photos', type=Path, help='real camera photos (JPEG and RAW) to compare as well')
    parser.add_argument('--skip-geometry', action='store_true')
    args = parser.parse_args()
    report = Report()
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        check_numpy(args, report, work)
        if not args.skip_geometry:
            check_geometry(args, report, work)
        files = make_jpegs(work)
        if args.photos:
            files += sorted(p for p in args.photos.rglob('*') if p.is_file() and not p.name.startswith('.'))
        check_files(args, report, files, work)
        check_extras(args, report, files, work)
    return report.summary()


if __name__ == '__main__':
    sys.exit(main())
