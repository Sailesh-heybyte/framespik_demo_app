"""Desktop grade.py mask weights and _local_masks against fpk_probe edit-grade-masks.

Radial and linear weights are float32 and must be bit-exact. _local_masks is a
picture: float32 bits, or the grade's rint-to-uint8 pixel rule when powf,
GaussianBlur, or bilateralFilter moved a last bit. Kind 2 calls subject_matte.cut;
until that exists the probe raises NOT-PORTED and that case counts.
"""

from __future__ import annotations

import tempfile
from pathlib import Path

import numpy as np

from edit_compare_common import (
    check_pixels,
    make_parser,
    read_px,
    require_probe,
    run_probe,
    same_f32,
    setup_desktop,
    write_px,
    print_total,
)


def picture(height, width):
    image = np.empty((height, width, 3), np.float32)
    for y in range(height):
        for x in range(width):
            image[y, x, 0] = np.float32((x + 0.5) / width)
            image[y, x, 1] = np.float32((y + 0.5) / height)
            image[y, x, 2] = np.float32(1.0) - image[y, x, 0]
    image[0, 0] = (0.0, 0.04, 0.04045)
    if width > 1:
        image[0, 1] = (0.04046, 0.5, 1.0)
    return image


def row_text(row):
    return ",".join(str(int(value)) for value in row)


def ops_for(rows):
    names = ["powf"] if rows else []
    gauss = False
    bilateral = False
    for row in rows:
        if row[-5] or row[-4] or row[-2]:
            gauss = True
        if row[-1] > 0:
            bilateral = True
    if gauss:
        names.append("cv2.GaussianBlur")
    if bilateral:
        names.append("cv2.bilateralFilter")
    return ", ".join(names)


def check_value(diffs, name, desk, phone, op=None):
    desk = np.asarray(desk)
    phone = np.asarray(phone)
    if desk.shape != phone.shape or desk.dtype != phone.dtype:
        diffs.append(f"{name}: shape/dtype {desk.shape} {desk.dtype} != {phone.shape} {phone.dtype}")
        return
    if desk.dtype == np.uint8:
        if not np.array_equal(desk, phone):
            diffs.append(f"{name}: uint8 bytes differ")
        return
    if desk.dtype != np.float32:
        diffs.append(f"{name}: dtype {desk.dtype}")
        return
    if same_f32(desk, phone):
        return
    if not op:
        diffs.append(f"{name}: float32 bits differ")
        return
    left = np.clip(np.rint(desk * 255.0), 0, 255).astype(np.uint8)
    right = np.clip(np.rint(phone * 255.0), 0, 255).astype(np.uint8)
    before = len(diffs)
    check_pixels(diffs, name, left, right, op)
    if len(diffs) == before and np.array_equal(left, right):
        print(f"{name}: float32 bits differ, uint8 identical, op: {op}")


def main():
    parser = make_parser("Compare grade.py mask weights and _local_masks with the C++ probe.")
    args = parser.parse_args()
    missing = require_probe(args.probe)
    if missing is not None:
        return missing
    setup_desktop(args.desktop)
    from photoCulling.services.cullGrade.editing.grade import (
        _local_masks,
        _people_source,
        linear_weight,
        radial_weight,
    )

    diffs = []
    with tempfile.TemporaryDirectory(prefix="fpk-grade-masks-") as folder:
        root = Path(folder)
        image = picture(8, 10)
        image_path = root / "ramp.px"
        write_px(image_path, image)
        tall = picture(350, 12)
        tall_path = root / "tall.px"
        write_px(tall_path, tall)
        outside = image.copy()
        outside[1, 1] = (1.5, -0.2, 0.25)
        outside_path = root / "outside.px"
        write_px(outside_path, outside)
        raw = np.arange(24, dtype=np.uint8).reshape(4, 2, 3)
        raw_path = root / "raw.px"
        write_px(raw_path, raw)

        def run_weight(name, desk, command):
            out = root / f"{name}.px"
            try:
                run_probe(args.probe, ["edit-grade-masks", *command, str(out)])
                check_value(diffs, name, desk, read_px(out))
            except RuntimeError as err:
                diffs.append(f"{name}: {err}")

        run_weight(
            "radial",
            radial_weight((8, 10), 0.1, 0.2, 0.85, 0.9, 50.0, False),
            ["radial", "8", "10", "0.1", "0.2", "0.85", "0.9", "50", "0"],
        )
        run_weight(
            "radial-inverted",
            radial_weight((8, 10), 0.1, 0.2, 0.85, 0.9, 50.0, True),
            ["radial", "8", "10", "0.1", "0.2", "0.85", "0.9", "50", "1"],
        )
        run_weight(
            "radial-feather0",
            radial_weight((6, 7), 0.0, 0.0, 1.0, 1.0, 0.0, False),
            ["radial", "6", "7", "0", "0", "1", "1", "0", "0"],
        )
        run_weight(
            "radial-degenerate",
            radial_weight((5, 5), 0.4, 0.2, 0.4, 0.8, -20.0, True),
            ["radial", "5", "5", "0.4", "0.2", "0.4", "0.8", "-20", "1"],
        )
        run_weight(
            "linear",
            linear_weight((8, 10), 0.0, 1.0, 1.0, 0.0, False),
            ["linear", "8", "10", "0", "1", "1", "0", "0"],
        )
        run_weight(
            "linear-inverted",
            linear_weight((8, 10), 0.0, 1.0, 1.0, 0.0, True),
            ["linear", "8", "10", "0", "1", "1", "0", "1"],
        )
        run_weight(
            "linear-coincident",
            linear_weight((4, 6), 0.3, 0.3, 0.3, 0.3, False),
            ["linear", "4", "6", "0.3", "0.3", "0.3", "0.3", "0"],
        )

        def run_people(name, masks):
            out = root / f"{name}.px"
            command = ["edit-grade-masks", "people", str(image_path), str(out)]
            if masks is None:
                command.append("none")
            else:
                command.extend(row_text(row) for row in masks["rows"])
            try:
                text = run_probe(args.probe, command).strip()
                desk = _people_source(image, masks)
                if desk is None:
                    if text != "none":
                        diffs.append(f"{name}: probe said {text!r}, desktop returned a copy")
                    return
                if text != "copy":
                    diffs.append(f"{name}: probe said {text!r}, desktop returned a copy")
                    return
                check_value(diffs, name, desk, read_px(out))
            except RuntimeError as err:
                diffs.append(f"{name}: {err}")

        run_people("people-none", None)
        run_people("people-radial", {"amount": 100, "rows": [[0, 0, 0, 1000, 1000, 40, 0, 10, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0]]})
        run_people("people-kind2", {"amount": 100, "rows": [[2, 100, 100, 900, 800, 40, 0, 10, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0]]})
        run_people("people-kind3", {"amount": 100, "rows": [[3, 1, 0, 0, 1000, 1000, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0]]})

        def run_local(name, rgb, path, scale, masks, source=None, op=None):
            out = root / f"{name}.px"
            command = ["edit-grade-masks", "local", str(path), str(out), str(scale)]
            if masks is None:
                command.append("none")
            else:
                command.append(str(int(masks["amount"])))
                command.extend(row_text(row) for row in masks["rows"])
            if source is not None:
                source_path = root / f"{name}-source.px"
                write_px(source_path, source)
                command.extend(["--source", str(source_path)])
            try:
                run_probe(args.probe, command)
                check_value(diffs, name, _local_masks(rgb, masks, scale, source), read_px(out), op)
            except RuntimeError as err:
                diffs.append(f"{name}: {err}")

        run_local("local-none", outside, outside_path, 1.0, None)
        run_local("local-scale0", outside, outside_path, 0.0, {"amount": 100, "rows": [[0, 0, 0, 1000, 1000, 50, 0, 80, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0]]})
        run_local("local-empty-rows", outside, outside_path, 1.0, {"amount": 100, "rows": []})
        run_local("local-u8-scale0", raw, raw_path, 0.0, {"amount": 50, "rows": [[0, 0, 0, 1000, 1000, 10, 0, 20, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0]]})

        tone = [0, 100, 150, 900, 850, 40, 0, 50, 0, 15, -10, 20, -25, 30, 10, -15, 0, 0, 0, 0, 0]
        run_local("local-tone", image, image_path, 0.75, {"amount": 80, "rows": [tone]}, op=ops_for([tone]))
        linear_row = [1, 0, 1000, 1000, 0, 0, 0, -30, 20, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0]
        run_local("local-linear", image, image_path, 1.0, {"amount": 100, "rows": [linear_row]}, op=ops_for([linear_row]))
        texture_row = [0, 0, 0, 1000, 1000, 100, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 35, 0, 0, 0, 0]
        run_local("local-texture", image, image_path, 1.0, {"amount": 100, "rows": [texture_row]}, op=ops_for([texture_row]))
        clarity_row = [0, 0, 0, 1000, 1000, 100, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, -20, 0, 0, 0]
        run_local("local-clarity", tall, tall_path, 1.0, {"amount": 100, "rows": [clarity_row]}, op=ops_for([clarity_row]))
        dehaze_row = [0, 0, 0, 1000, 1000, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, -40, 0, 0]
        run_local("local-dehaze", image, image_path, 1.0, {"amount": 100, "rows": [dehaze_row]}, op=ops_for([dehaze_row]))
        sharp_row = [0, 0, 0, 1000, 1000, 100, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 45, 0]
        run_local("local-sharp", image, image_path, 1.0, {"amount": 100, "rows": [sharp_row]}, op=ops_for([sharp_row]))
        noise_row = [0, 0, 0, 1000, 1000, 100, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 60]
        run_local("local-noise", image, image_path, 1.0, {"amount": 100, "rows": [noise_row]}, op=ops_for([noise_row]))
        second = [1, -1000, -1000, 0, 0, 0, 1, 0, -25, 0, 0, 0, 0, 0, 0, 0, 0, 0, 15, 0, 0]
        run_local("local-two", image, image_path, 1.0, {"amount": 100, "rows": [tone, second]}, op=ops_for([tone, second]))
        sky = [3, 1, 0, 0, 1000, 1000, 0, 0, 20, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0]
        run_local("local-sky", image, image_path, 1.0, {"amount": 100, "rows": [sky]}, op=ops_for([sky]))
        foliage = [3, 2, 200, 200, 800, 900, 30, 1, 0, 15, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0]
        run_local("local-foliage", image, image_path, 0.5, {"amount": 120, "rows": [foliage]}, op=ops_for([foliage]))
        unknown = [3, 9, 100, 100, 700, 700, 25, 0, 0, 0, 30, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0]
        run_local("local-region-unknown", image, image_path, 1.0, {"amount": 100, "rows": [unknown]}, op=ops_for([unknown]))
        run_local(
            "local-source-ignored",
            image,
            image_path,
            1.0,
            {"amount": 100, "rows": [linear_row]},
            source=picture(8, 10) * np.float32(0.25),
            op=ops_for([linear_row]),
        )
        people = [2, 100, 100, 900, 800, 40, 1, 25, 0, 10, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0]
        run_local("local-kind2", image, image_path, 1.0, {"amount": 100, "rows": [people]}, op=ops_for([people]))

    return print_total(diffs)


if __name__ == "__main__":
    raise SystemExit(main())
