"""Step 2: jpeg_xmp.without_padding and _fit, byte for byte.

The full develop_crs packet is still compared by compare_edit_step1's panel values
feeding edit-xmp once that probe is run on the host. This script checks the JPEG
packet fitting, which is pure bytes.
"""
from __future__ import annotations

import argparse
import subprocess
import sys
import tempfile
from pathlib import Path

PACKET = (
    '<?xpacket begin="" id="W5M0MpCehiHzreSzNTczkc9d"?>\n'
    '<x:xmpmeta xmlns:x="adobe:ns:meta/"></x:xmpmeta>\n'
    + (' ' * 40)
    + '\n<?xpacket end="w"?>\n'
)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--desktop", type=Path, required=True)
    parser.add_argument("--probe", required=True)
    parser.add_argument("--presets", type=Path, default=Path(r"C:\fpk\testshots"))
    args = parser.parse_args()
    if not Path(args.probe).is_file():
        print("TOTAL differences: NOT RUN")
        print(f"op: probe is missing ({args.probe})")
        return 2
    sys.path.insert(0, str(args.desktop))
    from photoCulling.services.cullGrade.sidecars import jpeg_xmp

    diffs = 0
    with tempfile.TemporaryDirectory() as tmp:
        path = Path(tmp) / "packet.txt"
        path.write_text(PACKET, encoding="utf-8")
        pad = subprocess.run([args.probe, "edit-jpegxmp", "pad", str(path)], capture_output=True, text=True)
        fit = subprocess.run([args.probe, "edit-jpegxmp", "fit", str(path)], capture_output=True, text=True)
        if pad.returncode != 0 or pad.stdout != jpeg_xmp.without_padding(PACKET):
            print("without_padding differs")
            diffs += 1
        phone = bytes.fromhex(fit.stdout.strip()) if fit.returncode == 0 else b""
        if phone != jpeg_xmp._fit(PACKET):
            print("jpeg _fit bytes differ")
            diffs += 1
    print(f"TOTAL differences: {diffs}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
