"""Stage 4.2 check: faces_center.analyze_subjects, desktop against phone, on real photos.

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
    from photoCulling.services.cullGrade.culling import faces_center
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
        out = subprocess.run([args.probe, 'subjects', str(photo), str(args.models / 'face-detect.fpkm'),
                              str(args.models / 'face-landmarks.fpkm'), str(args.models / 'face-identity.fpkm')],
                             capture_output=True, text=True)
        if out.returncode:
            print(photo.name, 'probe failed:', out.stderr.strip())
            differences += 1
            continue
        phone = json.loads(out.stdout)
        thumb, detect = decode.decode_for_analysis(photo)
        desk = faces_center.analyze_subjects(thumb, photo, detect)
        problems = []
        for key in ['faceCount', 'primaryFaceCount', 'eyesOpenWeighted', 'lookingStraight', 'mouthClosed', 'smileScore',
                    'subjectSharp', 'subjectSharpRaw', 'groupEyesOpenRate', 'closedPrimaryCount', 'colorRich',
                    'eyeBandMean', 'composeScore']:
            if not close(phone.get(key), desk.get(key)):
                problems.append(f'{key}: phone {phone.get(key)} desktop {desk.get(key)}')
        if phone['flags'] != desk['flags']:
            problems.append(f"flags: phone {phone['flags']} desktop {desk['flags']}")
        faces = desk.get('faces') or []
        main_index = next((i for i, f in enumerate(faces) if f is desk.get('main')), -1)
        if phone['mainIndex'] != main_index:
            problems.append(f"main face: phone {phone['mainIndex']} desktop {main_index}")
        standing = [next(i for i, f in enumerate(faces) if f is s) for s in desk.get('standing') or []]
        if phone['standing'] != standing:
            problems.append(f"standing: phone {phone['standing']} desktop {standing}")
        if len(phone['faces']) != len(faces):
            problems.append(f"faces: phone {len(phone['faces'])} desktop {len(faces)}")
        for index, (mine, theirs) in enumerate(zip(phone['faces'], faces)):
            signals = theirs.get('eyeSignals') or {}
            pairs = {
                'cx': theirs['cx'], 'cy': theirs['cy'], 'area': theirs['area'], 'eyesOpen': theirs['eyesOpen'],
                'eyeClosed': theirs['eyeClosed'], 'eyeUncertain': theirs['eyeUncertain'],
                'eyesExcused': theirs['eyesExcused'], 'glasses': theirs['glasses'], 'profile': theirs['profile'],
                'state': signals.get('state'), 'lidOpen': theirs['lidOpen'], 'pitch': theirs['pitch'],
                'mouthOpen': theirs['mouthOpen'], 'looking': theirs['looking'], 'yaw': theirs['yaw'],
                'mouthClosed': theirs['mouthClosed'], 'sharpRaw': theirs['sharpRaw'],
                'eyeBandMean': theirs['eyeBandMean'], 'colorSat': theirs['colorSat'],
                'subjectness': theirs['subjectness'], 'weight': theirs['weight'],
                'embedding': 0 if theirs.get('embedding') is None else len(theirs.get('embedding')),
            }
            for key, value in pairs.items():
                if not close(mine[key], value):
                    problems.append(f'face {index} {key}: phone {mine[key]} desktop {value}')
        status = 'same' if not problems else f'{len(problems)} DIFFERENT'
        print(f"{photo.name}: {phone['faceCount']} faces, flags {phone['flags']} — {status}")
        for line in problems[:12]:
            print('   ', line)
        differences += len(problems)
    print('identical decisions' if not differences else f'{differences} differences')
    return 1 if differences else 0


if __name__ == '__main__':
    sys.exit(main())
