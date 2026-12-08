"""Stage 4.3 check: analyze.finish_session, desktop against phone, on a whole shoot.

Every bucket, star, role, winner, stack, person, flag and reason must be identical.
Numbers must agree to 1e-5 (relative), as in the per-photo checks.
"""

from __future__ import annotations

import argparse
import json
import math
import subprocess
import sys
import types
from pathlib import Path

from compare_faces import decode_fpkm

TOL = 1e-5


def walk(path, a, b, bad):
    if isinstance(a, dict) and isinstance(b, dict):
        if set(a) != set(b):
            bad.append((path + ' keys', sorted(set(a) ^ set(b)), ''))
        for k in a.keys() & b.keys():
            walk(f'{path}.{k}', a[k], b[k], bad)
    elif isinstance(a, list) and isinstance(b, list):
        if len(a) != len(b):
            bad.append((path + ' length', len(a), len(b)))
            return
        for i, (x, y) in enumerate(zip(a, b)):
            walk(f'{path}[{i}]', x, y, bad)
    elif isinstance(a, bool) or isinstance(b, bool) or isinstance(a, str) or isinstance(b, str) or a is None or b is None:
        if a != b:
            bad.append((path, a, b))
    elif isinstance(a, (int, float)) and isinstance(b, (int, float)):
        if not math.isclose(float(a), float(b), rel_tol=TOL, abs_tol=TOL):
            bad.append((path, a, b))
    elif a != b:
        bad.append((path, a, b))


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument('--desktop', type=Path, required=True)
    parser.add_argument('--probe', required=True)
    parser.add_argument('--models', type=Path, required=True)
    parser.add_argument('--scene', type=Path, required=True)
    parser.add_argument('--shoot', default='')
    parser.add_argument('photos', nargs='+', type=Path)
    args = parser.parse_args()
    sys.path.insert(0, str(args.desktop))

    import tempfile

    import onnxruntime as ort
    from insightface.model_zoo.arcface_onnx import ArcFaceONNX
    from insightface.model_zoo.landmark import Landmark
    from insightface.model_zoo.scrfd import SCRFD
    from photoCulling.services.cullGrade.culling import analyze
    from photoCulling.services.cullGrade.culling.metrics import CullMetrics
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

    photos = [p.resolve() for p in args.photos]
    frames = [analyze._analyze_one(photo, None) for photo in photos]
    analyze.attach_embeddings(frames)
    desk = json.loads(json.dumps(analyze.finish_session(frames, CullMetrics(shootType=args.shoot.split(';')[0], **dict(zip(('duplicates', 'blinks', 'focus'), args.shoot.split(';')[1:])))), default=str))

    out = subprocess.run([args.probe, 'session', str(args.models / 'face-detect.fpkm'), str(args.models / 'face-landmarks.fpkm'),
                          str(args.models / 'face-identity.fpkm'), str(args.scene), args.shoot or '-', *map(str, photos)],
                         capture_output=True, text=True)
    if out.returncode:
        print('probe failed:', out.stderr.strip()[-600:])
        return 1
    phone = json.loads(out.stdout)
    bad: list = []
    walk('', phone, desk, bad)
    print(f"shoot={args.shoot or 'Other'} photos={len(photos)} stacks={desk['stackCount']} "
          f"roles={desk['roles']} groups={desk['cullGroups']}")
    for path, a, b in bad[:40]:
        print('   ', path, 'phone', a, 'desktop', b)
    print('TOTAL differences:', len(bad))
    return 1 if bad else 0


if __name__ == '__main__':
    raise SystemExit(main())
