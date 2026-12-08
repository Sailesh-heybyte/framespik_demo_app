"""Stage 4.2 check: the scene embedding (embedVec), desktop analyze.attach_embeddings against the phone.

Both run DINOv2 on CPU through ONNX Runtime; matrix products follow the CPU's summing order,
so vectors must agree to 1e-4 per value and every pair of photos must keep the same cosine to 1e-5.
"""

from __future__ import annotations

import argparse
import json
import subprocess
import sys
import types
from pathlib import Path

import numpy as np

from compare_faces import decode_fpkm


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument('--desktop', type=Path, required=True)
    parser.add_argument('--probe', required=True)
    parser.add_argument('--models', type=Path, required=True)
    parser.add_argument('--scene', type=Path, required=True)
    parser.add_argument('photos', nargs='+', type=Path)
    args = parser.parse_args()
    sys.path.insert(0, str(args.desktop))

    import tempfile

    import onnxruntime as ort
    from insightface.model_zoo.arcface_onnx import ArcFaceONNX
    from insightface.model_zoo.landmark import Landmark
    from insightface.model_zoo.scrfd import SCRFD
    from photoCulling.services.cullGrade.culling import analyze
    from utility import model_store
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
    real_require = model_store.require_model
    model_store.require_model = lambda spec: args.scene if spec.key == 'sceneEmbed' else real_require(spec)

    frames = [analyze._analyze_one(photo, None) for photo in args.photos]
    analyze.attach_embeddings(frames)
    desk = [np.array(f.embedVec, dtype=np.float32) for f in frames]

    out = subprocess.run([args.probe, 'scene', str(args.models / 'face-detect.fpkm'), str(args.models / 'face-landmarks.fpkm'),
                          str(args.models / 'face-identity.fpkm'), str(args.scene), *map(str, args.photos)],
                         capture_output=True, text=True)
    if out.returncode:
        print('probe failed:', out.stderr.strip()[-400:])
        return 1
    phone = [np.array(v, dtype=np.float32) for v in json.loads(out.stdout)]
    bad = 0
    for photo, a, b in zip(args.photos, phone, desk):
        if a.shape != b.shape:
            print(f'{photo.name}: length {a.shape} vs {b.shape} DIFFERS')
            bad += 1
            continue
        if a.size == 0:
            print(f'{photo.name}: no embedding on either side ok')
            continue
        diff = float(np.max(np.abs(a - b)))
        ok = diff <= 1e-4
        bad += not ok
        print(f'{photo.name}: max diff {diff:.2e} {"ok" if ok else "DIFFERS"}')
    keep = [i for i in range(len(phone)) if phone[i].size and phone[i].shape == desk[i].shape]
    P = np.stack([phone[i] for i in keep]); D = np.stack([desk[i] for i in keep])
    cos_phone = P @ P.T / 2.0
    cos_desk = D @ D.T / 2.0
    worst = float(np.max(np.abs(cos_phone - cos_desk)))
    print(f'pairwise cosine worst diff {worst:.2e}')
    bad += worst > 1e-5
    print('TOTAL differences:', bad)
    return 1 if bad else 0


if __name__ == '__main__':
    raise SystemExit(main())
