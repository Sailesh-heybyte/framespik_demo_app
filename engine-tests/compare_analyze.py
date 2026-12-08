"""Stage 4.2 check: analyze._analyze_one (the whole FrameRecord), desktop against phone, on real photos.

Decisions (counts, flags, eye states, main face, standing faces) must be identical.
Numbers must agree to 1e-5 (relative): the desktop's small matrix products and
np.convolve go through BLAS, whose summing order belongs to the CPU.
"""

from __future__ import annotations

import argparse
import json
import math
import os
import subprocess
import sys
import types
from pathlib import Path

import numpy as np

from compare_faces import decode_fpkm

TOL = 1e-5


def close(a, b) -> bool:
    if a is None or b is None:
        return a is None and b is None
    if isinstance(a, bool) or isinstance(b, bool):
        return bool(a) == bool(b)
    if isinstance(a, (int, float)) and isinstance(b, (int, float)):
        return math.isclose(float(a), float(b), rel_tol=TOL, abs_tol=TOL)
    return a == b


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument('--desktop', type=Path, required=True)
    parser.add_argument('--probe', required=True)
    parser.add_argument('--models', type=Path, required=True)
    parser.add_argument('photos', nargs='+', type=Path)
    args = parser.parse_args()
    sys.path.insert(0, str(args.desktop))

    import tempfile

    import onnxruntime as ort
    from insightface.model_zoo.arcface_onnx import ArcFaceONNX
    from insightface.model_zoo.landmark import Landmark
    from insightface.model_zoo.scrfd import SCRFD
    from photoCulling.services.cullGrade.culling import analyze
    import cv2
    import hashlib
    from photoCulling.services.cullGrade.imaging import decode
    from utility.embeddings import album_v3

    work = Path(tempfile.mkdtemp())
    paths = {}
    for key, name in [('det', 'face-detect'), ('lmk', 'face-landmarks'), ('id', 'face-identity')]:
        paths[key] = work / f'{key}.onnx'
        paths[key].write_bytes(decode_fpkm(args.models / f'{name}.fpkm'))
    cpu = ['CPUExecutionProvider']
    detector = SCRFD(model_file=str(paths['det']), session=ort.InferenceSession(str(paths['det']), providers=cpu))
    detector.prepare(0, input_size=(640, 640), det_thresh=0.5)
    app = types.SimpleNamespace(
        det_model=detector,
        landmarks=Landmark(model_file=str(paths['lmk']), session=ort.InferenceSession(str(paths['lmk']), providers=cpu)),
        models={'recognition': ArcFaceONNX(model_file=str(paths['id']), session=ort.InferenceSession(str(paths['id']), providers=cpu))},
    )
    album_v3.init_face_app = lambda det_size=None: app

    differences = 0
    for photo in args.photos:
        out = subprocess.run([args.probe, 'analyze', str(photo), str(args.models / 'face-detect.fpkm'),
                              str(args.models / 'face-landmarks.fpkm'), str(args.models / 'face-identity.fpkm')],
                             capture_output=True, text=True)
        if out.returncode:
            print(photo.name, 'probe failed:', out.stderr.strip()[-400:])
            differences += 1
            continue
        phone = json.loads(out.stdout)
        frame = analyze._analyze_one(photo, None)
        desk = {}
        for key in phone:
            value = getattr(frame, key, None)
            if key in ('ahash', 'dhash', 'phash'):
                value = str(int(value or 0))
            elif key == 'capturedAt':
                value = value.isoformat() if value is not None else None
            elif key == 'layers':
                value = [[l['id'], bool(l['pass']), l['score']] for l in (value or [])]
            elif key == 'faceLayout':
                value = [list(map(float, t)) for t in (value or [])]
            elif key == 'faceMaps':
                value = [[m['x'], m['y'], m['w'], m['h'], m['eyesClosed'], m['lookingAway'], m['blur'], m['glasses']] for m in (value or [])]
            elif key == 'faceCards':
                value = [[c['eyesOpen'], c['isMain'], c['standing'], c['looking']] for c in (value or [])]
            elif key == 'identityVec':
                value = len(value) if value is not None else 0
            elif key == 'salientBox':
                value = list(value) if value else []
            elif key == 'embedThumb':
                t = getattr(frame, '_embed_thumb', None)
                value = '0x0:' + hashlib.sha256(b'').hexdigest()[:16] if t is None else \
                    f'{t.shape[1]}x{t.shape[0]}:' + hashlib.sha256(np.ascontiguousarray(t).tobytes()).hexdigest()[:16]
            desk[key] = value
        bad = []
        def walk(k, a, b):
            if isinstance(a, list) and isinstance(b, list):
                if len(a) != len(b):
                    bad.append((k, a, b)); return
                for i, (x, y) in enumerate(zip(a, b)):
                    walk(f'{k}[{i}]', x, y)
            elif isinstance(a, list) or isinstance(b, list):
                if not (k == 'flags' and sorted(a) == sorted(b)):
                    bad.append((k, a, b))
            elif not close(a, b):
                bad.append((k, a, b))
        for key in phone:
            if key == 'flags':
                if phone[key] != list(desk[key] or []):
                    bad.append((key, phone[key], desk[key]))
                continue
            walk(key, phone[key], desk[key])
        differences += len(bad)
        print(f"{photo.name}: {'identical' if not bad else str(len(bad)) + ' differ'}  faces={phone['faceCount']} flags={phone['flags']}")
        for k, a, b in bad[:12]:
            print('   ', k, 'phone', a, 'desktop', b)
    print('TOTAL differences:', differences)
    return 1 if differences else 0


if __name__ == '__main__':
    raise SystemExit(main())
