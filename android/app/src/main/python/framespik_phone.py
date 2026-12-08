"""Runs the desktop cullGrade package on the phone.

The Python here is the desktop's own code (copied beside this file as desktop_django).
Face models already downloaded for the Kotlin scan are reused via FPK_MODELS_DIR.
Adobe .dcp profiles, when present, are read from FRAMESPIK_ADOBE_CAMERA_PROFILES.
"""

from __future__ import annotations

import json
import os
import sys
import traceback
from pathlib import Path


def _root() -> Path:
    return Path(__file__).resolve().parent / "desktop_django"


def prepare(models_dir: str, profiles_dir: str) -> str:
    root = _root()
    if str(root) not in sys.path:
        sys.path.insert(0, str(root))
    if models_dir:
        os.environ["FPK_MODELS_DIR"] = models_dir
    if profiles_dir:
        os.environ["FRAMESPIK_ADOBE_CAMERA_PROFILES"] = profiles_dir
    os.environ["V3_ORT_EP"] = "cpu"
    return "ok"


def _metrics(level: str):
    from photoCulling.services.cullGrade.culling.metrics import CullMetrics

    name = {"strict": "strict", "lenient": "lenient"}.get((level or "moderate").lower(), "moderate")
    if level in ("H", "L", "M"):
        name = {"H": "strict", "L": "lenient", "M": "moderate"}[level]
    return CullMetrics.from_mapping({
        "duplicates": name,
        "blinks": name,
        "focus": name,
        "shootType": "Wedding",
    })


def _usable(path: Path) -> bool:
    raw = path.suffix.lower() in {".arw", ".cr2", ".cr3", ".nef", ".nrw", ".dng", ".raf", ".orf", ".rw2", ".pef", ".srw"}
    if not raw:
        return path.is_file()
    try:
        import rawpy  # noqa: F401
    except ImportError:
        return False
    return path.is_file()


def _install_phone_faces(face_map: dict) -> None:
    """The phone already ran SCRFD + ArcFace + 106 points. Feed those into the desktop measurer."""
    import numpy as np

    import photoCulling.services.cullGrade.culling.faces_center as faces_center

    faces_center._phone_face_map = face_map
    if getattr(faces_center, "_phone_patched", False):
        return
    original = faces_center._album_mark_faces

    def from_phone(image, source_path):
        if image is None or source_path is None:
            return []
        key = str(source_path)
        current = getattr(faces_center, "_phone_face_map", {})
        spec = current.get(key) or current.get(Path(key).name)
        if not spec:
            return []
        try:
            doc = json.loads(Path(spec).read_text())
        except (OSError, ValueError):
            return []
        wh = doc.get("WH") or [image.shape[1], image.shape[0]]
        src_w = float(wh[0] or image.shape[1])
        src_h = float(wh[1] or image.shape[0])
        scale_x = image.shape[1] / src_w
        scale_y = image.shape[0] / src_h
        measured = []
        for face in doc.get("faces") or []:
            pos = face.get("facePosition") or []
            if len(pos) < 3:
                continue
            box = np.array([pos[0][0] * scale_x, pos[0][1] * scale_y, pos[2][0] * scale_x, pos[2][1] * scale_y], dtype=np.float32)
            flat5 = face.get("landmarks5") or []
            if len(flat5) < 10:
                continue
            kps = np.array(flat5, dtype=np.float32).reshape(5, 2)
            kps[:, 0] *= scale_x
            kps[:, 1] *= scale_y
            outline = None
            flat106 = face.get("landmarks106") or []
            if len(flat106) >= 212:
                outline = np.array(flat106, dtype=np.float32).reshape(-1, 2)
                outline[:, 0] *= scale_x
                outline[:, 1] *= scale_y
            embedding = tuple(face.get("embedding") or [])
            row = faces_center._measure_face(image, box, kps, embedding, outline)
            if row is not None:
                measured.append(row)
        return measured

    def wrapped(rgb, source_path=None, detect_image=None):
        image = detect_image if detect_image is not None else rgb
        built = from_phone(image, source_path)
        if built:
            return built
        try:
            return original(rgb, source_path, detect_image)
        except Exception:
            return []

    faces_center._album_mark_faces = wrapped
    faces_center._phone_patched = True


def analyze_paths(paths_json: str, strictness: str, models_dir: str, profiles_dir: str, faces_json: str = "{}") -> str:
    """Whole-shoot cull. `paths_json` is a JSON array of file paths. Returns the desktop session JSON."""
    prepare(models_dir, profiles_dir)
    _install_phone_faces(json.loads(faces_json or "{}"))
    from photoCulling.services.cullGrade.culling.analyze import analyze_paths as desktop_analyze

    paths = [Path(item) for item in json.loads(paths_json or "[]")]
    result = desktop_analyze([path for path in paths if _usable(path)], metrics=_metrics(strictness))
    return json.dumps(result, default=str)


def develop_photo(src: str, dest: str, models_dir: str, profiles_dir: str) -> str:
    """Camera Raw develop, then the desktop auto colour when the profile is missing."""
    prepare(models_dir, profiles_dir)
    source = Path(src)
    out = Path(dest)
    out.parent.mkdir(parents=True, exist_ok=True)
    try:
        from photoCulling.services.cullGrade.editing.camera_raw import develop

        opened = develop(source, max_edge=2048)
        if opened is not None:
            opened.image.save(out, format="JPEG", quality=92)
            return json.dumps({
                "stage": "4.5",
                "engine": "desktop-python",
                "source": "cameraRaw",
                "whiteBalance": "asShot",
                "temperatureK": int(round(opened.temperature)),
                "tint": opened.tint,
                "cameraProfile": opened.camera_profile,
                "width": opened.image.width,
                "height": opened.image.height,
            })
    except Exception:
        traceback.print_exc()

    from photoCulling.services.cullGrade.editing.auto_color import corrected_preview

    image = corrected_preview(source, "medium", 2048)
    image.save(out, format="JPEG", quality=92)
    return json.dumps({
        "stage": "4.5",
        "engine": "desktop-python",
        "source": "autoColor",
        "whiteBalance": "auto",
        "temperatureK": 0,
        "width": image.width,
        "height": image.height,
    })
