"""Compare a phone editSelfTest pull with golden_edit.py.

Prints TOTAL differences: NOT RUN while either side is still the skeleton
(status not-run, no panel / XMP / pixels). A later step replaces that once
both sides write those files.
"""
import argparse
import json
from pathlib import Path


def load_manifest(folder: Path, label: str):
    path = folder / "manifest.json"
    if not path.is_file():
        print(f"{label} manifest missing: {path}")
        return None
    return json.loads(path.read_text(encoding="utf-8"))


def not_run(reason: str):
    print("TOTAL differences: NOT RUN")
    print("max pixel diff: NOT RUN")
    print("percent pixels differing: NOT RUN")
    print(f"op: {reason}")
    raise SystemExit(2)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--phone", required=True)
    parser.add_argument("--golden", required=True)
    args = parser.parse_args()
    phone = load_manifest(Path(args.phone), "phone")
    golden = load_manifest(Path(args.golden), "golden")
    if phone is None or golden is None:
        not_run("a manifest is missing")
    phone_cases = phone.get("cases") or []
    golden_cases = golden.get("cases") or []
    if not phone_cases or not golden_cases:
        not_run("a case list is empty")
    if phone.get("ran") is not True or golden.get("ran") is not True:
        not_run("self-test skeleton wrote no panels, XMP, or pixels")
    phone_ids = [row.get("id") for row in phone_cases]
    golden_ids = [row.get("id") for row in golden_cases]
    if phone_ids != golden_ids:
        print(f"case list differs: phone {len(phone_ids)} golden {len(golden_ids)}")
        print("TOTAL differences: NOT RUN")
        print("max pixel diff: NOT RUN")
        print("percent pixels differing: NOT RUN")
        print("op: case ids do not match, so pixels were not compared")
        raise SystemExit(2)
    not_run("renders are not compared yet")


if __name__ == "__main__":
    main()
