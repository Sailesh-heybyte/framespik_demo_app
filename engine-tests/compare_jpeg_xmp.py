"""jpeg_xmp.write_packet against desktop v5.0.3, byte for byte.

The packet file is the UTF-8 of the Python str (newline stays ``\\n``).
``edit-jpegxmp write <jpeg> <packet> <out> [orientation]`` must leave <out>
identical to what ``write_packet`` writes. read / pad / fit are checked too.
"""

from __future__ import annotations

import io
import tempfile
from pathlib import Path

from edit_compare_common import make_parser, not_run, print_total, require_probe, run_probe, setup_desktop

FOREIGN = (
    '<?xpacket begin="" id="W5M0MpCehiHzreSzNTczkc9d"?>\n'
    '<x:xmpmeta xmlns:x="adobe:ns:meta/">\n'
    ' <rdf:RDF xmlns:rdf="http://www.w3.org/1999/02/22-rdf-syntax-ns#">\n'
    '  <rdf:Description rdf:about="" xmlns:xmp="http://ns.adobe.com/xap/1.0/"\n'
    '   xmp:Rating="3"/>\n'
    ' </rdf:RDF>\n'
    '</x:xmpmeta>\n'
    '<?xpacket end="w"?>'
)

STEP2 = (
    '<?xpacket begin="" id="W5M0MpCehiHzreSzNTczkc9d"?>\n'
    '<x:xmpmeta xmlns:x="adobe:ns:meta/"></x:xmpmeta>\n'
    + (" " * 40)
    + '\n<?xpacket end="w"?>\n'
)


def probe_message(exc: Exception) -> str:
    text = str(exc).strip()
    prefix = "error: "
    return text[len(prefix) :] if text.startswith(prefix) else text


def app(marker: int, payload: bytes) -> bytes:
    return bytes([0xFF, marker]) + (len(payload) + 2).to_bytes(2, "big") + payload


def u16(value: int, endian: str) -> bytes:
    return value.to_bytes(2, endian)


def u32(value: int, endian: str) -> bytes:
    return value.to_bytes(4, endian)


def tiff_exif(endian: str, orientation: int | None) -> bytes:
    from photoCulling.services.cullGrade.sidecars import jpeg_xmp

    order = b"II" if endian == "little" else b"MM"
    entries = []
    if orientation is not None:
        entries.append((0x0112, orientation))
    body = order + u16(42, endian) + u32(8, endian) + u16(len(entries), endian)
    for tag, value in entries:
        body += u16(tag, endian) + u16(3, endian) + u32(1, endian) + u16(value, endian) + b"\x00\x00"
    body += u32(0, endian)
    return app(0xE1, jpeg_xmp.EXIF_HEADER + body)


def tiff_mpf(endian: str, offsets: list[int]) -> bytes:
    from photoCulling.services.cullGrade.sidecars import jpeg_xmp

    order = b"II" if endian == "little" else b"MM"
    table_off = 8 + 2 + 12 + 4
    body = order + u16(42, endian) + u32(8, endian) + u16(1, endian)
    body += u16(0xB002, endian) + u16(7, endian) + u32(len(offsets) * 16, endian) + u32(table_off, endian)
    body += u32(0, endian)
    for offset in offsets:
        body += b"\x00" * 8 + u32(offset & 0xFFFFFFFF, endian) + b"\x00" * 4
    return app(0xE2, jpeg_xmp.MPF_HEADER + body)


def xmp_seg(text: str) -> bytes:
    from photoCulling.services.cullGrade.sidecars import jpeg_xmp

    return app(0xE1, jpeg_xmp.XMP_HEADER + text.encode("utf-8"))


def sos() -> bytes:
    return b"\xff\xda" + (6).to_bytes(2, "big") + b"\x00\x00\x00\x00" + b"\x00\x11\x22\xff\x00\xff\xd9"


def jfif() -> bytes:
    return app(0xE0, b"JFIF\x00\x01\x01\x00\x00\x01\x00\x01\x00\x00")


def pillow_jpeg(orientation: int | None = None, xmp: str | None = None) -> bytes:
    from PIL import Image

    image = Image.new("RGB", (32, 24), (20, 40, 60))
    kwargs = {"format": "JPEG", "quality": 90}
    if orientation:
        exif = Image.Exif()
        exif[0x0112] = orientation
        kwargs["exif"] = exif.tobytes()
    if xmp is not None:
        kwargs["xmp"] = xmp.encode("utf-8")
    buf = io.BytesIO()
    image.save(buf, **kwargs)
    return buf.getvalue()


def pillow_mpo(xmp: str | None = None) -> bytes:
    from PIL import Image

    kwargs = {}
    if xmp is not None:
        kwargs["xmp"] = xmp.encode("utf-8")
    buf = io.BytesIO()
    Image.new("RGB", (32, 24), (200, 10, 10)).save(
        buf, "MPO", save_all=True, append_images=[Image.new("RGB", (16, 12), (10, 200, 10))], **kwargs
    )
    return buf.getvalue()


def text_cases(diffs: list[str], probe: str, root: Path) -> None:
    """read / pad / fit. These subcommands are already dispatched by probe.cpp."""
    from photoCulling.services.cullGrade.sidecars import jpeg_xmp

    packets = {
        "step2": STEP2,
        "foreign": FOREIGN,
        "unicode-gap": "</x:xmpmeta>\u00a0\u3000\u2028<?xpacket end=\"w\"?>",
        "fs-gap": "</x:xmpmeta>\x1c\x1d<?xpacket end=\"w\"?>",
        "two": "</x:xmpmeta>   <?xpacket end=\"w\"?>TAIL</x:xmpmeta>  <?xpacket end=\"w\"?>",
        "keep64": "A" + (" " * 64) + "</x:xmpmeta><?xpacket end=\"w\"?>",
        "trim": ("X" * 64000) + "</x:xmpmeta>\n<?xpacket end=\"w\"?>",
        "cafe": "caf\u00e9 </x:xmpmeta>\n<?xpacket end=\"w\"?>",
        "none": "no trailer",
    }
    for name, packet in packets.items():
        path = root / f"{name}.txt"
        path.write_bytes(packet.encode("utf-8"))
        try:
            pad = run_probe(probe, ["edit-jpegxmp", "pad", str(path)])
        except RuntimeError as exc:
            diffs.append(f"pad {name}: {probe_message(exc)}")
            continue
        if pad != jpeg_xmp.without_padding(packet):
            diffs.append(f"pad {name}: text differs")
        try:
            fit = run_probe(probe, ["edit-jpegxmp", "fit", str(path)])
            phone = bytes.fromhex(fit.strip())
        except RuntimeError as exc:
            diffs.append(f"fit {name}: {probe_message(exc)}")
            continue
        except ValueError:
            diffs.append(f"fit {name}: probe hex is not bytes")
            continue
        if phone != jpeg_xmp._fit(packet):
            diffs.append(f"fit {name}: bytes differ ({len(phone)} vs {len(jpeg_xmp._fit(packet))})")

    huge = root / "huge.txt"
    huge.write_bytes(b"x" * 70000)
    try:
        run_probe(probe, ["edit-jpegxmp", "fit", str(huge)])
        diffs.append("fit too-big: probe did not fail")
    except RuntimeError as exc:
        message = probe_message(exc)
        try:
            jpeg_xmp._fit("x" * 70000)
            diffs.append("fit too-big: desktop did not fail")
        except Exception as desk:
            if message != str(desk):
                diffs.append(f"fit too-big: desktop {str(desk)!r} != probe {message!r}")

    plain = pillow_jpeg()
    with_xmp = pillow_jpeg(xmp=FOREIGN)
    bad = bytearray(with_xmp)
    at = bad.find(jpeg_xmp.XMP_HEADER)
    bad[at + len(jpeg_xmp.XMP_HEADER) + 4] = 0xFF
    for name, blob in (("read-none", plain), ("read-xmp", with_xmp), ("read-ignore", bytes(bad))):
        photo = root / f"{name}.jpg"
        photo.write_bytes(blob)
        try:
            got = run_probe(probe, ["edit-jpegxmp", "read", str(photo)])
        except RuntimeError as exc:
            diffs.append(f"{name}: {probe_message(exc)}")
            continue
        desk = jpeg_xmp.read_packet(photo)
        if got != desk:
            diffs.append(f"{name}: text differs")


def write_cases(root: Path) -> list[tuple[str, bytes, str, int | None]]:
    tail = sos()
    head = b"\xff\xd8" + jfif()
    cases: list[tuple[str, bytes, str, int | None]] = [
        ("pillow-insert", pillow_jpeg(), FOREIGN, None),
        ("pillow-replace", pillow_jpeg(xmp=FOREIGN), FOREIGN.replace('Rating="3"', 'Rating="5"'), None),
        ("pillow-orient", pillow_jpeg(orientation=1), FOREIGN, 6),
        ("pillow-orient-8", pillow_jpeg(orientation=1, xmp=FOREIGN), FOREIGN, 8),
        ("mpo-add", pillow_mpo(), FOREIGN, None),
        ("mpo-grow", pillow_mpo(FOREIGN), FOREIGN + "<!--" + ("Z" * 400) + "-->", 1),
        ("exif-ii", head + tiff_exif("little", 1) + tail, FOREIGN, 6),
        ("exif-mm", head + tiff_exif("big", 3) + tail, FOREIGN, 8),
        ("exif-none", head + tiff_exif("little", 1) + tail, FOREIGN, None),
        ("exif-zero", head + tiff_exif("little", 1) + tail, FOREIGN, 0),
        ("exif-nine", head + tiff_exif("little", 1) + tail, FOREIGN, 9),
        ("exif-no-tag", head + tiff_exif("little", None) + tail, FOREIGN, 6),
        ("exif-bad-order", head + app(0xE1, b"Exif\x00\x00XX" + b"\x00" * 20) + tail, FOREIGN, 6),
        ("mpf-grow", head + tiff_mpf("little", [0, 1000, 2000]) + xmp_seg(FOREIGN) + tail, FOREIGN + "EXTRA", None),
        ("mpf-mm", head + tiff_mpf("big", [0, 50]) + tail, FOREIGN, None),
        ("mpf-after", head + jfif() + app(0xEE, b"Adobe\x00") + tiff_mpf("little", [0, 80]) + tail, FOREIGN, None),
        ("mpf-refit", head + tiff_mpf("little", [0, 4000]) + xmp_seg(FOREIGN + (" " * 80)) + tail, FOREIGN, None),
        ("ff-pad", b"\xff\xd8\xff\xff\xff" + jfif() + tail, FOREIGN, None),
        ("standalone", head + b"\xff\x01" + tail, FOREIGN, None),
        ("unicode-gap", head + tail, "</x:xmpmeta>\u00a0\u3000\u2028<?xpacket end=\"w\"?>", None),
        ("fs-gap", head + tail, "</x:xmpmeta>\x1c\x1d<?xpacket end=\"w\"?>", None),
        ("no-trailer", head + tail, "no trailer here", None),
        ("two-trailers", head + tail, "</x:xmpmeta>   <?xpacket end=\"w\"?>TAIL</x:xmpmeta>  <?xpacket end=\"w\"?>", None),
        ("exif-after-app2", head + app(0xE2, b"OTHER") + tiff_exif("little", 1) + tail, FOREIGN, 6),
        ("soi-sos", b"\xff\xd8" + tail, FOREIGN, None),
        ("com", b"\xff\xd8" + app(0xFE, b"comment") + tail, FOREIGN, None),
        ("trim", head + tail, ("X" * 64000) + "</x:xmpmeta>\n<?xpacket end=\"w\"?>", None),
        ("keep64", head + tail, "A" + (" " * 64) + "</x:xmpmeta><?xpacket end=\"w\"?>", None),
        ("empty", head + tail, "", None),
        ("cafe", head + tail, "caf\u00e9 </x:xmpmeta>\n<?xpacket end=\"w\"?>", None),
        ("second-xmp", head + xmp_seg(FOREIGN) + xmp_seg("second </x:xmpmeta><?xpacket end=\"w\"?>") + tail, FOREIGN + "MORE", None),
        ("not-jpeg", b"not-a-real-jpeg", FOREIGN, None),
        ("too-big", head + tail, "x" * 70000, None),
        ("mpf-overflow", head + tiff_mpf("little", [0, 1]) + xmp_seg("A" * 10000) + tail, FOREIGN, None),
        ("mpf-too-big", head + tiff_mpf("little", [0, 0xFFFFFFFF]) + xmp_seg("A") + tail, FOREIGN + ("Z" * 50), None),
    ]
    # A second write of the same packet is a zero delta: MPF offsets must stay put.
    seed = root / "delta0-seed"
    seed.mkdir(parents=True, exist_ok=True)
    photo = seed / "photo.jpg"
    photo.write_bytes(head + tiff_mpf("little", [0, 1234]) + tail)
    from photoCulling.services.cullGrade.sidecars import jpeg_xmp

    jpeg_xmp.write_packet(photo, FOREIGN)
    cases.append(("delta0", photo.read_bytes(), FOREIGN, None))
    return cases


def compare_write(diffs: list[str], probe: str, root: Path, blob: bytes, packet: str, orientation: int | None, name: str) -> str | None:
    """None when this case ran. The wiring error when probe.cpp rejected write."""
    from photoCulling.services.cullGrade.sidecars import jpeg_xmp

    src = root / name / "src"
    desk = root / name / "desk"
    phone = root / name / "phone"
    for folder in (src, desk, phone):
        folder.mkdir(parents=True, exist_ok=True)
    src_path = src / "photo.jpg"
    desk_path = desk / "photo.jpg"
    phone_path = phone / "photo.jpg"
    packet_path = root / name / "packet.bin"
    src_path.write_bytes(blob)
    desk_path.write_bytes(blob)
    packet_path.write_bytes(packet.encode("utf-8"))

    desk_err = None
    desk_bytes = None
    try:
        jpeg_xmp.write_packet(desk_path, packet, orientation)
        desk_bytes = desk_path.read_bytes()
    except Exception as exc:
        desk_err = str(exc)

    args = ["edit-jpegxmp", "write", str(src_path), str(packet_path), str(phone_path)]
    if orientation is not None:
        args.append(str(int(orientation)))
    phone_err = None
    phone_bytes = None
    try:
        run_probe(probe, args)
        phone_bytes = phone_path.read_bytes()
    except RuntimeError as exc:
        phone_err = probe_message(exc)
    if phone_err and "edit-jpegxmp read|pad|fit" in phone_err:
        return phone_err
    if src_path.read_bytes() != blob:
        diffs.append(f"{name}: probe modified the input jpeg")
    if desk_err or phone_err:
        if desk_err != phone_err:
            diffs.append(f"{name}: desktop {desk_err!r} != probe {phone_err!r}")
        return None
    if desk_bytes != phone_bytes:
        limit = min(len(desk_bytes), len(phone_bytes))
        at = next((i for i in range(limit) if desk_bytes[i] != phone_bytes[i]), limit)
        diffs.append(f"{name}: bytes differ at {at} (desktop {len(desk_bytes)}, probe {len(phone_bytes)})")
    return None


def main() -> int:
    parser = make_parser("jpeg_xmp write_packet, byte for byte with desktop v5.0.3")
    args = parser.parse_args()
    missing = require_probe(args.probe)
    if missing is not None:
        return missing
    setup_desktop(args.desktop)
    try:
        from photoCulling.services.cullGrade.sidecars import jpeg_xmp  # noqa: F401
        from PIL import Image  # noqa: F401
    except Exception as exc:
        return not_run(f"could not import jpeg_xmp or Pillow ({exc})")

    diffs: list[str] = []
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        text_cases(diffs, args.probe, root)
        blocked = None
        try:
            cases = write_cases(root)
        except Exception as exc:
            return not_run(f"could not build JPEG fixtures ({exc})")
        for name, blob, packet, orientation in cases:
            blocked = compare_write(diffs, args.probe, root, blob, packet, orientation, name)
            if blocked:
                break
    if blocked:
        if diffs:
            diffs.append("write: NOT RUN (probe.cpp rejects edit-jpegxmp write)")
            return print_total(diffs)
        return not_run(
            "engine-tests/probe.cpp handles edit-jpegxmp and rejects write before probes/jpeg_xmp_probe.cpp"
        )
    return print_total(diffs)


if __name__ == "__main__":
    raise SystemExit(main())
