"""List the desktop side of the device edit self-test. Does not render.

The phone's editSelfTest writes the same case list and also does not render.
Neither file is a golden image. compare_device.py reports NOT RUN until a later
step fills panel JSON, XMP, and pixels.
"""
import argparse
import json
from pathlib import Path

PRESETS = (
    "A3", "B11", "B17", "B25", "B40", "B45", "Sy 4", "Sy 10", "Wedding 4", "Wedding 16",
    "filmic-daylight-hdr", "autumn-portrait", "Interstellar", "T&O", "night-blue",
)
EXTS = {".jpg", ".jpeg", ".png", ".cr3", ".arw", ".dng", ".nef", ".raf", ".rw2"}


def photos_in(folder: Path):
    found = []
    if not folder.is_dir():
        return found
    for path in folder.iterdir():
        if path.is_file() and path.suffix.lower() in EXTS:
            found.append(path)
    return found


def cases_for(folder: Path):
    photos = photos_in(folder) + photos_in(folder / "ARAW")
    photos.sort(key=lambda path: path.name)
    rows = []
    for photo in photos:
        rows.append({
            "id": f"auto__{photo.name}",
            "photo": str(photo),
            "kind": "auto",
            "event": True,
            "preset": "",
            "strength": None,
            "status": "not-run",
        })
        for preset in PRESETS:
            for strength in (100, 50):
                rows.append({
                    "id": f"preset__{photo.name}__{preset}__{strength}",
                    "photo": str(photo),
                    "kind": "preset",
                    "event": False,
                    "preset": preset,
                    "strength": strength,
                    "status": "not-run",
                })
    return rows


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--input", required=True)
    parser.add_argument("--out", required=True)
    args = parser.parse_args()
    folder = Path(args.input)
    if not folder.is_dir():
        raise SystemExit(f"golden_edit: input directory is missing: {folder}")
    rows = cases_for(folder)
    body = {
        "kind": "edit-self-test",
        "side": "desktop",
        "status": "skeleton",
        "ran": False,
        "reason": "cases are listed only; no panel, XMP, or pixels are written",
        "photos": len({row["photo"] for row in rows}),
        "cases": rows,
    }
    dest = Path(args.out)
    dest.mkdir(parents=True, exist_ok=True)
    (dest / "manifest.json").write_text(json.dumps(body, ensure_ascii=False), encoding="utf-8")
    print(f"golden_edit: skeleton only, {body['photos']} photos, {len(rows)} cases, no renders written")


if __name__ == "__main__":
    main()
