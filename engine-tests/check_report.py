"""Check one engine imaging report (from the phone or from fpk_probe) against the desktop.

On the phone, FpkNative.imagingReport(path) returns a JSON report for a photo. Copy that
JSON and the same photo to a computer with the desktop's v5.0.3 Python, then:

    python check_report.py --desktop <desktop>/resources/django --photo DSC01234.ARW --report report.json

Every value is compared exactly (floats as hex floats). Exit code 0 means identical.
"""

from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path


def desktop_report(desktop: Path, photo: Path) -> dict:
    sys.path.insert(0, str(desktop))
    from photoCulling.services.cullGrade.imaging import decode, exif_read, hashes, orientation

    thumb, detect = decode.decode_for_analysis(photo)
    gray = decode.gray_u8(thumb)
    mean, std = decode.luma_stats(gray)
    exif = exif_read.read_exif(photo)

    def hexed(value):
        return None if value is None else float(value).hex()

    return {
        'thumb': [thumb.shape[1], thumb.shape[0]],
        'detect': None if detect is None else [detect.shape[1], detect.shape[0]],
        'contentKey': hashes.content_key(photo),
        'laplacian': hexed(decode.laplacian_var(gray)),
        'lumaMean': hexed(mean),
        'lumaStd': hexed(std),
        'ahash': str(hashes.ahash64(gray)),
        'dhash': str(hashes.dhash64(gray)),
        'signature': [hexed(x) for x in hashes.color_signature(thumb)],
        'sourceOrientation': orientation.source_orientation(photo),
        'exif': {
            'capturedAt': exif['capturedAt'].isoformat() if exif['capturedAt'] else None,
            'camera': exif['camera'],
            'exposureBias': hexed(exif['exposureBias']),
            'exposureTime': hexed(exif['exposureTime']),
            'fNumber': hexed(exif['fNumber']),
            'iso': hexed(exif['iso']),
            'focalLength': hexed(exif['focalLength']),
            'exifWidth': exif['exifWidth'],
            'exifHeight': exif['exifHeight'],
        },
    }


def normalise_hex(value):
    """'0x1.8p+1' and C's '0x1.8p+1' agree; C may print 0 as '0x0p+0' where Python prints '0x0.0p+0'."""
    if isinstance(value, str) and value.startswith(('0x', '-0x')):
        return float.fromhex(value)
    if isinstance(value, list):
        return [normalise_hex(v) for v in value]
    if isinstance(value, dict):
        return {k: normalise_hex(v) for k, v in value.items()}
    return value


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument('--desktop', type=Path, required=True)
    parser.add_argument('--photo', type=Path, required=True)
    parser.add_argument('--report', type=Path, required=True)
    args = parser.parse_args()
    phone = normalise_hex(json.loads(args.report.read_text()))
    desktop = normalise_hex(desktop_report(args.desktop, args.photo))
    differences = []
    for key, value in desktop.items():
        if key == 'exif':
            for field, expected in value.items():
                if phone['exif'].get(field) != expected:
                    differences.append(f'exif.{field}: phone {phone["exif"].get(field)!r}, desktop {expected!r}')
        elif phone.get(key) != value:
            differences.append(f'{key}: phone {phone.get(key)!r:.120}, desktop {value!r:.120}')
    for line in differences:
        print('DIFF', line)
    print('identical' if not differences else f'{len(differences)} differences')
    return 1 if differences else 0


if __name__ == '__main__':
    sys.exit(main())
