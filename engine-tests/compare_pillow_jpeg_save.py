"""Desktop Pillow 12.2 JPEG save versus edit-pillow_jpeg_save.

Byte compare. A file that differs by one byte is a difference. The pixel rule
is not used: write_corrected's JPEG is the file itself.

  python engine-tests/compare_pillow_jpeg_save.py --desktop desktop-503/resources/django --probe build/engine-tests/fpk_probe
"""

from __future__ import annotations

import io
import struct
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

from edit_compare_common import make_parser, print_total, require_probe, run_probe, setup_desktop, write_px


def check_bytes(diffs: list[str], name: str, desk: bytes, phone: bytes) -> None:
    if desk == phone:
        return
    limit = min(len(desk), len(phone))
    at = next((i for i in range(limit) if desk[i] != phone[i]), limit)
    diffs.append(f"{name}: {len(desk)} bytes vs {len(phone)} bytes, first difference at {at}")


def pattern(height: int, width: int, channels: int):
    import numpy as np

    if channels == 1:
        values = np.empty((height, width), np.uint8)
        for y in range(height):
            for x in range(width):
                values[y, x] = (x * 17 + y * 9) & 255
        return values
    values = np.empty((height, width, 3), np.uint8)
    for y in range(height):
        for x in range(width):
            values[y, x] = ((x * 13 + y * 3) & 255, (x * 7 + 20) & 255, (y * 19 + 4) & 255)
    return values


def save_desktop(image, path: Path, **kwargs) -> bytes:
    from PIL import Image

    mode = "L" if image.ndim == 2 else "RGB"
    Image.fromarray(image, mode).save(path, "JPEG", **kwargs)
    return path.read_bytes()


def le16(n: int) -> bytes:
    return struct.pack("<H", n)


def le32(n: int) -> bytes:
    return struct.pack("<I", n)


def render_ifd(at: int, entries: list[tuple[int, int, int, bytes]]) -> tuple[bytes, int]:
    count = len(entries)
    directory = 2 + count * 12 + 4
    cursor = at + directory
    rows = b""
    aux = b""
    for tag, typ, n, payload in entries:
        if len(payload) <= 4:
            value = payload.ljust(4, b"\x00")
        else:
            blob = payload if len(payload) % 2 == 0 else payload + b"\x00"
            value = le32(cursor)
            aux += blob
            cursor += len(blob)
        rows += le16(tag) + le16(typ) + le32(n) + value
    return le16(count) + rows + le32(0) + aux, cursor


def crafted_exif() -> bytes:
    """Little-endian IFD0 plus an Exif IFD and a GPS IFD, the way a camera file is laid out."""
    exif_entries = [
        (0x829A, 5, 1, le32(1) + le32(200)),
        (0x829D, 5, 1, le32(28) + le32(10)),
        (0x8827, 3, 1, le16(200)),
        (0x9000, 7, 4, b"0231"),
        (0x927C, 7, 5, b"ABCDE"),
        (0xA002, 4, 1, le32(8000)),
    ]
    make = b"Canon\x00"
    ifd0_dir = 2 + 4 * 12 + 4
    exif_at = 8 + ifd0_dir + (len(make) + len(make) % 2)
    exif_blob, gps_at = render_ifd(exif_at, exif_entries)
    gps_entries = [
        (0, 1, 4, bytes((2, 3, 0, 0))),
        (1, 2, 2, b"N\x00"),
        (2, 5, 3, le32(10) + le32(1) + le32(20) + le32(1) + le32(30) + le32(1)),
    ]
    gps_blob, _end = render_ifd(gps_at, gps_entries)
    ifd0, end = render_ifd(
        8,
        [
            (0x010F, 2, 6, make),
            (0x0112, 3, 1, le16(6)),
            (0x8769, 4, 1, le32(exif_at)),
            (0x8825, 4, 1, le32(gps_at)),
        ],
    )
    if end != exif_at:
        raise RuntimeError(f"crafted IFD0 ended at {end}, Exif IFD at {exif_at}")
    return b"Exif\x00\x00" + b"II*\x00" + le32(8) + ifd0 + exif_blob + gps_blob


def probe_save(probe, px: Path, out: Path, image_args: list[str]) -> bytes:
    run_probe(probe, ["edit-pillow_jpeg_save", "save", str(px), str(out), *image_args])
    return out.read_bytes()


def main() -> int:
    parser = make_parser("Pillow 12.2 JPEG save at q95, subsampling, EXIF and ICC")
    args = parser.parse_args()
    missing = require_probe(args.probe)
    if missing is not None:
        return missing
    setup_desktop(args.desktop)
    from PIL import Image

    from photoCulling.services.cullGrade.imaging.color_management import (
        SRGB_ICC,
        jpeg_save_options,
        upright_exif,
    )

    diffs: list[str] = []
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        icc_out = root / "icc.bin"
        run_probe(args.probe, ["edit-pillow_jpeg_save", "icc", str(icc_out)])
        check_bytes(diffs, "SRGB_ICC", SRGB_ICC, icc_out.read_bytes())

        pictures = [(1, 1, 3), (7, 5, 3), (8, 8, 3), (16, 15, 3), (17, 13, 3), (32, 24, 3), (5, 3, 1)]
        for height, width, channels in pictures:
            array = pattern(height, width, channels)
            px = root / f"p{height}x{width}x{channels}.px"
            write_px(px, array)
            desk_path = root / f"d{height}x{width}x{channels}.jpg"
            phone_path = root / f"e{height}x{width}x{channels}.jpg"
            desk = save_desktop(array, desk_path, quality=95, optimize=True, icc_profile=SRGB_ICC)
            phone = probe_save(
                args.probe,
                px,
                phone_path,
                ["95", "1", "-1", "0", "0", "1", "-", "-"],
            )
            check_bytes(diffs, f"q95 {height}x{width}x{channels}", desk, phone)

        array = pattern(17, 13, 3)
        px = root / "base.px"
        write_px(px, array)
        for subsampling in (0, 1, 2):
            desk = save_desktop(
                array,
                root / f"sub{subsampling}.jpg",
                quality=95,
                optimize=True,
                subsampling=subsampling,
                icc_profile=SRGB_ICC,
            )
            phone = probe_save(
                args.probe,
                px,
                root / f"esub{subsampling}.jpg",
                ["95", "1", str(subsampling), "0", "0", "1", "-", "-"],
            )
            check_bytes(diffs, f"subsampling {subsampling}", desk, phone)

        desk = save_desktop(array, root / "plain.jpg", quality=95, optimize=False)
        phone = probe_save(args.probe, px, root / "eplain.jpg", ["95", "0", "-1", "0", "0", "0", "-", "-"])
        check_bytes(diffs, "q95 optimize off, no ICC", desk, phone)

        desk = save_desktop(array, root / "dpi.jpg", quality=95, optimize=True, dpi=(72.5, 71.5), icc_profile=SRGB_ICC)
        phone = probe_save(args.probe, px, root / "edpi.jpg", ["95", "1", "-1", "72.5", "71.5", "1", "-", "-"])
        check_bytes(diffs, "dpi round 72.5, 71.5", desk, phone)

        exif = Image.Exif()
        exif[0x010F] = "Canon"
        exif[0x0110] = "R5"
        exif[0x0112] = 6
        exif[0x0132] = "2020:01:02 03:04:05"
        exif_path = root / "simple.exif"
        exif_path.write_bytes(exif.tobytes())
        desk = save_desktop(
            array,
            root / "exif.jpg",
            quality=95,
            optimize=True,
            exif=exif.tobytes(),
            icc_profile=SRGB_ICC,
        )
        phone = probe_save(
            args.probe,
            px,
            root / "eexif.jpg",
            ["95", "1", "-1", "0", "0", "1", str(exif_path), "-"],
        )
        check_bytes(diffs, "q95 EXIF and ICC copy", desk, phone)

        xmp = b'<x:xmpmeta xmlns:tiff="http://ns.adobe.com/tiff/1.0/" tiff:Orientation="6"/>'
        xmp_path = root / "note.xmp"
        xmp_path.write_bytes(xmp)
        desk = save_desktop(array, root / "xmp.jpg", quality=95, optimize=True, xmp=xmp, icc_profile=SRGB_ICC)
        phone = probe_save(
            args.probe,
            px,
            root / "exmp.jpg",
            ["95", "1", "-1", "0", "0", "1", "-", str(xmp_path)],
        )
        check_bytes(diffs, "q95 XMP and ICC", desk, phone)

        options = jpeg_save_options(exif.tobytes())
        desk = save_desktop(array, root / "corrected.jpg", quality=95, optimize=True, **options)
        run_probe(
            args.probe,
            ["edit-pillow_jpeg_save", "corrected", str(px), str(root / "ecorrected.jpg"), str(exif_path)],
        )
        check_bytes(diffs, "write_corrected save", desk, (root / "ecorrected.jpg").read_bytes())
        options = jpeg_save_options(None)
        desk = save_desktop(array, root / "corrected-none.jpg", quality=95, optimize=True, **options)
        run_probe(
            args.probe,
            ["edit-pillow_jpeg_save", "corrected", str(px), str(root / "ecorrected-none.jpg"), "-"],
        )
        check_bytes(diffs, "write_corrected save, no EXIF", desk, (root / "ecorrected-none.jpg").read_bytes())

        sources = [
            root / "exif.jpg",
            root / "plain.jpg",
            root / "xmp.jpg",
        ]
        crafted = root / "crafted.jpg"
        save_desktop(array, crafted, quality=95, optimize=True, exif=crafted_exif(), icc_profile=SRGB_ICC)
        sources.append(crafted)
        from PIL import Image as PilImage

        png = root / "shot.png"
        PilImage.fromarray(array, "RGB").save(png, "PNG", exif=exif.tobytes())
        sources.append(png)
        tiff = root / "shot.tif"
        PilImage.fromarray(array, "RGB").save(tiff, "TIFF", exif=exif.tobytes())
        sources.append(tiff)
        try:
            webp = root / "shot.webp"
            PilImage.fromarray(array, "RGB").save(webp, "WEBP", exif=exif.tobytes())
            sources.append(webp)
        except OSError:
            pass

        for source in sources:
            phone_path = root / (source.name + ".upright")
            run_probe(args.probe, ["edit-pillow_jpeg_save", "exif", str(source), str(phone_path)])
            desk_exif = upright_exif(source)
            phone = phone_path.read_bytes()
            if desk_exif is None:
                check_bytes(diffs, f"upright_exif {source.name}", b"NONE", phone)
            else:
                check_bytes(diffs, f"upright_exif {source.name}", desk_exif, phone)

        if args.photos:
            from edit_compare_common import iter_photos

            for photo in iter_photos(args.photos):
                phone_path = root / (photo.name + ".upright")
                run_probe(args.probe, ["edit-pillow_jpeg_save", "exif", str(photo), str(phone_path)])
                desk_exif = upright_exif(photo)
                phone = phone_path.read_bytes()
                if desk_exif is None:
                    check_bytes(diffs, f"upright_exif {photo.name}", b"NONE", phone)
                else:
                    check_bytes(diffs, f"upright_exif {photo.name}", desk_exif, phone)

    return print_total(diffs)


if __name__ == "__main__":
    sys.exit(main())
