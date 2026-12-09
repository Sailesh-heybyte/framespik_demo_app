"""Step 9 piece: event_memory peers/anchors and style_memory suggest.

auto_settings.auto_values is not translated. This script does not call it.
"""
from __future__ import annotations

import argparse
import json
import math
import subprocess
import sys
import tempfile
from pathlib import Path


STORE = {
    "a.jpg": {"t": 1000, "light": "daylight", "sceneLight": "daylight", "cast": [0.1, -0.2], "warmth": 4, "tint": 1,
              "skin": [50, 18, 40], "finish": {"exposure": 2, "contrast": 4, "blacks": 0, "whites": 1, "vibrance": 3},
              "sameCast": True},
    "b.jpg": {"t": 1100, "light": "daylight", "sceneLight": "daylight", "cast": [0.1, -0.15], "warmth": 8, "tint": 3,
              "skin": [52, 22, 44], "finish": {"exposure": 6, "contrast": 2, "blacks": 2, "whites": 1, "vibrance": 1}},
}
STYLE = {
    "rows": {
        "one": {"f": {"key": 0.4, "warm": 0.1, "chroma": 10, "spread": 0.3, "people": 1, "skinLight": 60},
                "light": "daylight", "r": {"warmth": 6, "exposure": 4}, "src": "edit"},
        "two": {"f": {"key": 0.42, "warm": 0.12, "chroma": 11, "spread": 0.28, "people": 1, "skinLight": 58},
                "light": "daylight", "r": {"warmth": 4, "exposure": 2}, "src": "edit"},
    }
}
FEATURES = {"key": 0.41, "warm": 0.11, "chroma": 10.5, "spread": 0.29, "people": 1, "skinLight": 59}


def close(a, b) -> bool:
    if isinstance(a, bool) or isinstance(b, bool):
        return bool(a) == bool(b)
    if isinstance(a, (int, float)) and isinstance(b, (int, float)):
        return math.isclose(float(a), float(b), rel_tol=0.0, abs_tol=1e-9)
    if isinstance(a, dict) and isinstance(b, dict):
        return set(a) == set(b) and all(close(a[k], b[k]) for k in a)
    if isinstance(a, list) and isinstance(b, list):
        return len(a) == len(b) and all(close(x, y) for x, y in zip(a, b))
    return a == b


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--desktop", type=Path, required=True)
    parser.add_argument("--probe", required=True)
    parser.add_argument("--presets", type=Path, default=Path(r"C:\fpk\testshots"))
    parser.add_argument("--photos", type=Path, default=None)
    parser.add_argument("--models", type=Path, default=None)
    args = parser.parse_args()
    if not Path(args.probe).is_file():
        print("TOTAL differences: NOT RUN")
        print(f"op: probe is missing ({args.probe})")
        return 2
    sys.path.insert(0, str(args.desktop))
    from photoCulling.services.cullGrade.editing import event_memory, style_memory

    diffs = 0
    with tempfile.TemporaryDirectory() as tmp:
        folder = Path(tmp)
        store = folder / "store.json"
        rows = folder / "rows.json"
        style = folder / "style.json"
        features = folder / "features.json"
        store.write_text(json.dumps(STORE), encoding="utf-8")
        peer_rows = event_memory.peers(STORE, "c.jpg", "daylight", 1050, (0.1, -0.2))
        rows.write_text(json.dumps(peer_rows), encoding="utf-8")
        style.write_text(json.dumps(STYLE), encoding="utf-8")
        features.write_text(json.dumps(FEATURES), encoding="utf-8")
        peers = subprocess.run([args.probe, "edit-event", "peers", str(store), "c.jpg", "daylight", "1050", "0.1,-0.2"],
                               capture_output=True, text=True)
        phone_peers = json.loads(peers.stdout) if peers.returncode == 0 else None
        if not close(phone_peers, peer_rows):
            print("event peers differ")
            diffs += 1
        for op, desk in (
            ("balance", event_memory.balance_anchor(peer_rows)),
            ("skin", event_memory.skin_anchor(peer_rows)),
            ("finish", event_memory.finish_anchor(peer_rows)),
        ):
            done = subprocess.run([args.probe, "edit-event", op, str(rows)], capture_output=True, text=True)
            phone = json.loads(done.stdout) if done.returncode == 0 else None
            if not close(phone, desk):
                print(f"event {op} differs")
                diffs += 1
        light = subprocess.run(
            [args.probe, "edit-event", "scene", str(store), "c.jpg", "warm", "1050", "0.1,-0.2"],
            capture_output=True, text=True)
        if light.stdout.strip() != event_memory.scene_light(STORE, "c.jpg", "warm", 1050, (0.1, -0.2)):
            print("scene light differs")
            diffs += 1
        suggest = subprocess.run(
            [args.probe, "edit-style", "suggest", str(style), str(features), "daylight", ""],
            capture_output=True, text=True)
        moves, evidence = style_memory.suggest(None, FEATURES, "daylight")
        # suggest(None) is empty. The store is the JSON the probe reads, so call the function's math
        # by pointing load at a directory. Use the in-process rows via a tiny root.
        root = folder / "root"
        root.mkdir()
        (root / "edit-style.json").write_text(json.dumps(STYLE), encoding="utf-8")
        moves, evidence = style_memory.suggest(root, FEATURES, "daylight", "")
        phone = json.loads(suggest.stdout) if suggest.returncode == 0 else {}
        if not close(phone.get("moves"), moves) or not close(phone.get("evidence"), evidence):
            print("style suggest differs")
            diffs += 1
    print(f"TOTAL differences: {diffs}")
    print("op: event_memory peers/scene/anchors and style_memory.suggest; auto_values was not called")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
