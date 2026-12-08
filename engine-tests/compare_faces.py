"""Stage 4.2 check: the phone's face models against InsightFace/album_v3 as the desktop runs them.

    python compare_faces.py --desktop <desktop v5.0.3>/resources/django --probe <fpk_probe> \
        --detect face-detect.fpkm --landmarks face-landmarks.fpkm [--identity face-identity.fpkm] photo.jpg ...

Boxes, scores, five points and 106 points must be identical. ArcFace vectors go through
skimage's float32 alignment (LAPACK), so they are compared by cosine (must be > 0.9999).
"""

from __future__ import annotations

import argparse
import json
import os
import sys
import tempfile
import types
from pathlib import Path

import numpy as np


def decode_fpkm(path: Path) -> bytes:
    import hashlib
    import struct

    raw = path.read_bytes()
    if raw[:4] != b'FPKM':
        return raw
    length = struct.unpack('<Q', raw[8:16])[0]
    key = b''
    counter = 0
    while len(key) < 4096:
        key += hashlib.sha256(b'framespik.model-file.v1' + counter.to_bytes(4, 'little')).digest()
        counter += 1
    key = np.frombuffer(key[:4096], np.uint8)
    data = np.frombuffer(raw[16:16 + length], np.uint8).copy()
    reps = np.resize(key, data.size)
    return (data ^ reps).tobytes()


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument('--desktop', type=Path, required=True)
    parser.add_argument('--probe', required=True)
    parser.add_argument('--detect', type=Path, required=True)
    parser.add_argument('--landmarks', type=Path, required=True)
    parser.add_argument('--identity', type=Path)
    parser.add_argument('photos', nargs='+', type=Path)
    args = parser.parse_args()
    sys.path.insert(0, str(args.desktop))

    import cv2
    import onnxruntime as ort
    from insightface.model_zoo.arcface_onnx import ArcFaceONNX
    from insightface.model_zoo.landmark import Landmark
    from insightface.model_zoo.scrfd import SCRFD
    from utility.embeddings import album_v3

    work = Path(tempfile.mkdtemp())
    det_path = work / 'det.onnx'
    det_path.write_bytes(decode_fpkm(args.detect))
    lmk_path = work / 'lmk.onnx'
    lmk_path.write_bytes(decode_fpkm(args.landmarks))
    detector = SCRFD(model_file=str(det_path), session=ort.InferenceSession(str(det_path), providers=['CPUExecutionProvider']))
    detector.prepare(0, input_size=(640, 640), det_thresh=0.5)
    landmark = Landmark(model_file=str(lmk_path), session=ort.InferenceSession(str(lmk_path), providers=['CPUExecutionProvider']))
    models = {}
    if args.identity:
        id_path = work / 'id.onnx'
        id_path.write_bytes(decode_fpkm(args.identity))
        models['recognition'] = ArcFaceONNX(model_file=str(id_path), session=ort.InferenceSession(str(id_path), providers=['CPUExecutionProvider']))
    app = types.SimpleNamespace(det_model=detector, landmarks=landmark, models=models)
    album_v3.init_face_app = lambda det_size=None: app

    failures = 0
    for photo in args.photos:
        rgb = cv2.cvtColor(cv2.imread(str(photo)), cv2.COLOR_BGR2RGB)
        px = work / 'in.px'
        with open(px, 'wb') as handle:
            handle.write(f'{rgb.shape[1]} {rgb.shape[0]} 3\n'.encode())
            handle.write(np.ascontiguousarray(rgb).tobytes())
        import subprocess
        out = subprocess.run([args.probe, 'faces', str(px), str(args.detect), str(args.landmarks), str(args.identity or '-')],
                             capture_output=True, text=True, env={**os.environ})
        if out.returncode:
            print('probe failed:', out.stderr)
            return 1
        phone = json.loads(out.stdout)
        bgr = cv2.cvtColor(rgb, cv2.COLOR_RGB2BGR)

        det, kpss = detector.detect(bgr, max_num=0, metric='default')
        desk_raw = [list(map(float, list(det[i]) + list(kpss[i].ravel()))) for i in range(det.shape[0])]
        mine_raw = [[float.fromhex(v) for v in row] for row in phone['raw']]
        ok_raw = desk_raw == mine_raw
        boxes, kps = album_v3._detect_faces_scrfd_raw(bgr, min_conf=0.70, keep_profile=True)
        desk_album = [] if boxes is None else [list(map(float, list(boxes[i]) + list(kps[i].ravel()))) for i in range(boxes.shape[0])]
        mine_album = [[float.fromhex(v) for v in row] for row in phone['album']]
        ok_album = desk_album == mine_album
        ok_lmk = True
        if boxes is not None:
            points = album_v3._landmarks_batch(landmark, bgr, boxes)
            mine_points = [np.array([float.fromhex(v) for v in row], np.float32).reshape(-1, 2) for row in phone['landmarks'] or []]
            ok_lmk = len(points) == len(mine_points) and all(np.array_equal(a, b) for a, b in zip(points, mine_points))
            if not ok_lmk and mine_points:
                print('  106-point max diff', max(float(np.abs(a - b).max()) for a, b in zip(points, mine_points)))
        print(f'{photo.name}: raw {len(desk_raw)} boxes {"same" if ok_raw else "DIFFERENT"}, '
              f'album {len(desk_album)} faces {"same" if ok_album else "DIFFERENT"}, 106 points {"same" if ok_lmk else "DIFFERENT"}')
        failures += (not ok_raw) + (not ok_album) + (not ok_lmk)
        if args.identity and boxes is not None:
            from utility.embeddings.album_v3 import _flush_arcface_batch
            from insightface.utils import face_align
            crops = [face_align.norm_crop(bgr, landmark=np.asarray(k, np.float32), image_size=112) for k in kps]
            feats = _flush_arcface_batch(crops, models['recognition'], len(crops))
            for i, feat in enumerate(feats):
                desk = feat / np.linalg.norm(feat)
                mine = np.array([float.fromhex(v) for v in phone['embeddings'][i]], np.float32)
                cos = float(np.dot(desk, mine))
                print(f'  face {i}: ArcFace cosine {cos:.6f}')
                failures += cos < 0.9999
    print('identical' if not failures else f'{failures} differences')
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main())
