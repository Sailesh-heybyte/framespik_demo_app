"""Compare desktop parse_develop and _ints with the edit-grade-parse probe.

The probe reads the text from a file so pipes, spaces, and non-ASCII bytes are
the same string on both sides. Stdout is json.dumps of the desktop value
(default separators, ensure_ascii). An OverflowError on the desktop and a
non-zero probe exit are the same result.

    python engine-tests/compare_grade_parse.py --desktop <desktop v5.0.3>/resources/django --probe <fpk_probe>
"""

from __future__ import annotations

import json
import tempfile
from pathlib import Path

from edit_compare_common import make_parser, print_total, require_probe, run_probe, setup_desktop


DEVELOP_CASES = [
    "",
    "   ",
    "hsl=red:10,0,0;orange:0,0,0;blue:1,2,3",
    "hsl=pink:1,2,3;red:0,0,1",
    " hsl = red:5,0,0",
    "grade=shadows:0,100,0;blend:40;balance:-10;midtones:1,0,0",
    "grade=shadows:1,0,0;blend:99999;balance:-999",
    "grade=blend:10;balance:5",
    "grade=shadows:0,0,0;blend:10",
    "grade=shadows:1,0,0|grade=blend:1",
    "detail=22,10,25,0,0,25",
    "detail=0,0,0,0,0,0",
    "detail=1,2,3",
    "detail=2.5,3.5,0.5,-0.5,-1.5,1.4",
    "detail=1abc,2,3,4,5,6",
    "detail= 1 , 2 , 3 , 4 , 5 , 6 ",
    "detail=nan,1,2,3,4,5",
    "detail=1,2,3,4,5,6,7,8",
    "detail=1,2,3,4,5,6|detail=0,0,0,0,0,0",
    "detail=1e20,0,0,0,0,1",
    "cal=0,38,38,55,-19,-10,5",
    "cal=1,2,3,4,5,6,7,8",
    "fx=0,0,0,0,0,0",
    "fx=46,-35,100,0,37,45",
    "fx=1,2,3,4,5",
    "lens=1,0",
    "lens=0,0",
    "crop=0,0,1000,1000,0",
    "crop=0,0,1000,1000,250",
    "crop=900,0,100,1000,0",
    "crop=-10,2000,500,500,9000",
    "crop=0,0,0,0,10",
    "crop=1000,1000,0,0,-4500",
    "look=Adobe-Standard:150",
    "look= Adobe Color :50",
    "look=vivid",
    "look=vivid:",
    "look=vivid:999",
    "look=has space:10",
    "look=" + "a" * 41 + ":10",
    "look=\tvivid\t: 50",
    "mono=1",
    "mono=10,-200,0,0,0,0,0,150",
    "mono=0,0,0,0,0,0,0,0",
    "mono=1,2,3,4,5,6,7,8,9",
    "para=-23,-74,11,-15,25,50,75",
    "para=0,0,0,0,10,20,30",
    "para=1,0,0,0,1,2",
    "orient=90,0",
    "orient=45,0",
    "orient=46,0",
    "orient=135,1",
    "orient=-90,0",
    "orient=-135,0",
    "orient=0,2",
    "orient=0,0",
    "orient=360,0",
    "orient=450,-3",
    "orient=-270,0",
    "orient=720,0",
    "masks=100;0,0,0,1000,1000,50,0,50,0,0,0,0,0,0",
    "masks=0;0,0,0,1000,1000,50,0,10,0,0,0,0,0,0",
    "masks=80;0,0,1000,1000,40,0,20,0,0",
    "masks=100;3,4,100,200,800,900,50,0,10,0,0,0,0,0,0",
    "masks=100;3,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20",
    "masks=50;1,10,20,10,80,30,0,5,0,0,0,0,0,0",
    "masks=50;1,10,20,10,20,30,0,5,0,0,0,0,0,0",
    "masks=50;0,100,100,50,40,20,0,5,0,0,0,0,0,0",
    "masks=250;" + ";".join(["0,0,0,1000,1000,10,0,1,0,0,0,0,0,0"] * 10),
    "masks=100;0,0,0,1000,1000,50,0,0,0,0,0,0,0,0",
    "masks=100;",
    "masks=100",
    "nr=50,0,50,50",
    "nr=40,-5,60,200",
    "nr=1,2,3",
    "lensfx=-150,80,25,3",
    "lensfx=0,40,0,0",
    "lensfx=1,200,0,0",
    "persp=10,0,0,0,100,0,0",
    "persp=0,0,0,0,100,0,0",
    "persp=0,0,0,0,80,0,0",
    "persp=0,0,0,1,100,0,0",
    "uncut=1",
    "uncut=",
    "uncut=0",
    "uncut=1|crop=10,10,900,900,0",
    "crop=10,10,900,900,0|uncut=1",
    "uncut=1|uncut=0|crop=1,2,3,4,0",
    "base=vivid",
    "base= vivid ",
    "base=\tvivid\t",
    "base=vi vid",
    "base=vivid|hsl=red:1,0,0|detail=1,0,0,0,0,0|uncut=1|crop=0,0,1000,1000,5",
    "hsl=red:1,0,0|hsl=blue:0,2,0",
    "hsl=red:1,0,0|hsl=pink:1,0,0",
    "hsl=red:2.5,3.5,-0.5",
    "|hsl=red:1,0,0|",
    "hsl",
    "hsl=red:100,0,0|grade=shadows:59,7,0;blend:100;balance:0|detail=22,10,25,0,0,25|fx=46,-35,100,0,37,45|cal=0,38,38,55,-19,-10,5",
    "\u00a0",
    "base=\u00a0vivid\u00a0",
    "detail=\u30001,2,3,4,5,6",
    "\u001chsl=red:1,0,0",
    "detail=\u001c1,2,3,4,5,6",
    "look=" + "A" * 40 + ":0",
    "base=" + "B" * 40,
    "orient=9223372036854775807,1",
]

INT_CASES = [
    ("2.5,3.5,0.5,-0.5,-1.5,-2.5,1.5,4.5", 8),
    ("1", 1),
    ("", 1),
    (",", 1),
    ("1,2", 3),
    ("  12 ", 1),
    ("1.5abc", 1),
    ("+2", 1),
    (".5", 1),
    ("1.", 1),
    ("1.e2", 1),
    ("1e2", 1),
    ("1e+2", 1),
    ("1E-1", 1),
    ("1_000", 1),
    ("1_000.5", 1),
    ("1__000", 1),
    ("nan", 1),
    ("NaN", 1),
    ("0x10", 1),
    ("  +1.25  ", 1),
    ("1e20", 1),
    ("9223372036854775808", 1),
    ("9007199254740993", 1),
    ("-9007199254740993", 1),
    ("\u00a01\u00a0", 1),
    ("\u001c1", 1),
    ("1,inf", 1),
    ("2.5", 0),
]

OVERFLOW_DEVELOP = [
    "detail=inf,0,0,0,0,0",
    "detail=1,inf,0,0,0,0",
    "detail=1e309,0,0,0,0,0",
    "hsl=red:inf,0,0",
    "orient=inf,0",
]

OVERFLOW_INTS = [
    ("inf", 1),
    ("+inf", 1),
    ("infinity", 1),
    ("1e400", 1),
    ("1,inf", 2),
    ("-infinity", 1),
]


def desktop_json(value) -> str:
    return json.dumps(value, ensure_ascii=True)


def probe_text(probe, args: list[str], text: str) -> str:
    with tempfile.TemporaryDirectory() as folder:
        path = Path(folder) / "in.txt"
        path.write_bytes(text.encode("utf-8"))
        out = run_probe(probe, [*args, str(path)])
    return out.strip()


def panel_strings() -> list[str]:
    from photoCulling.services.cullGrade.editing.panel import develop_payload

    edits = [
        {},
        {"profileOn": True, "profile": "vivid"},
        {"profileOn": True, "profile": "adobe-standard"},
        {"hslOn": True, "hsl": {"red": {"hue": 20, "saturation": -10, "luminance": 5}, "green": {"hue": 0, "sat": 0, "lum": 0}}},
        {"gradingOn": True, "grading": {"shadows": {"hue": 200, "sat": 15, "lum": -5}, "highlights": {"hue": 40, "sat": 0, "lum": 10, "on": False}, "blending": 70, "balance": -20}},
        {"detailOn": True, "sharpen": 40, "sharpenRadius": 1.2, "noiseLuma": 10},
        {"calibrationOn": True, "calRedHue": 12, "calBlueSat": -4},
        {"effectsOn": True, "vignette": -30, "grain": 15, "vignetteRound": -10, "grainSize": 40, "grainRough": 70},
        {"lensOn": True, "lensCa": True, "lensProfile": True},
        {"cropOn": True, "crop": {"left": 0.1, "top": 0.2, "right": 0.9, "bottom": 0.8, "angle": 2.5}},
        {"cropOn": True, "effectsOn": True, "vignette": -10, "crop": {"left": 0.1, "top": 0.0, "right": 1.0, "bottom": 1.0, "angle": 0}},
        {"orientation": {"rotate": 90, "flip": True}},
        {"orientation": {"rotate": -90, "flip": False}},
        {"profileOn": True, "monochrome": True, "hslOn": True, "grayMixer": {"red": 20, "blue": -15}},
        {"curvesOn": True, "parametric": {"shadows": -20, "darks": 10, "lights": 0, "highlights": 5, "shadowSplit": 30}},
        {"masksOn": True, "maskAmount": 80, "masks": [{"kind": "radial", "left": 0.1, "top": 0.1, "right": 0.8, "bottom": 0.9, "feather": 40, "exposure": 0.35, "contrast": 12, "clarity": -8}]},
        {"masksOn": True, "masks": [{"kind": "linear", "zeroX": 0.2, "zeroY": 0.2, "fullX": 0.8, "fullY": 0.9, "exposure": 0.4, "saturation": -20}]},
        {"masksOn": True, "masks": [{"kind": "region:clothes", "left": 0.2, "top": 0.2, "right": 0.8, "bottom": 0.9, "feather": 55, "exposure": 0.2, "highlights": -10}]},
        {"masksOn": True, "masks": [{"kind": "region:sky", "zeroX": 0.0, "zeroY": 0.0, "fullX": 1.0, "fullY": 0.4, "exposure": -0.3, "saturation": -15}]},
        {"masksOn": True, "masks": [{"kind": "subject", "left": 0.05, "top": 0.05, "right": 0.95, "bottom": 0.98, "inverted": True, "exposure": -0.1, "warmth": 6}]},
        {"transformOn": True, "perspVertical": 12, "perspRotate": 1.5, "perspScale": 110, "perspX": -4},
        {"lensOn": True, "lensVignette": -20, "lensVignetteMid": 40, "defringePurple": 4, "defringeGreen": 2},
        {"detailOn": True, "noiseColor": 30, "noiseLumaDetail": 40, "noiseColorSmooth": 70},
        {"profileOn": True, "profile": "A" * 32, "profileAmount": 80},
        {"profileOn": False},
    ]
    out = []
    for edit in edits:
        out.append(develop_payload(edit))
        out.append(develop_payload(edit, False))
    return out


def main() -> int:
    parser = make_parser("Compare grade.parse_develop and _ints with edit-grade-parse.")
    args = parser.parse_args()
    missing = require_probe(args.probe)
    if missing is not None:
        return missing
    setup_desktop(args.desktop)
    from photoCulling.services.cullGrade.editing.grade import _ints, parse_develop

    diffs: list[str] = []

    def check_develop(label: str, text: str) -> None:
        try:
            desk = desktop_json(parse_develop(text))
        except OverflowError:
            diffs.append(f"{label}: desktop OverflowError on a case that should return a dict")
            return
        try:
            phone = probe_text(args.probe, ["edit-grade-parse", "develop-file"], text)
        except RuntimeError as exc:
            diffs.append(f"{label}: probe failed ({exc})")
            return
        if desk != phone:
            diffs.append(f"{label}: {desk} != {phone}")

    def check_ints(label: str, text: str, count: int) -> None:
        try:
            desk = desktop_json(_ints(text, count))
        except OverflowError:
            diffs.append(f"{label}: desktop OverflowError on a case that should return a list")
            return
        try:
            phone = probe_text(args.probe, ["edit-grade-parse", "ints-file", str(count)], text)
        except RuntimeError as exc:
            diffs.append(f"{label}: probe failed ({exc})")
            return
        if desk != phone:
            diffs.append(f"{label}: {desk} != {phone}")

    def check_both_raise(label: str, call_desk, call_phone) -> None:
        desk_raised = False
        try:
            call_desk()
        except OverflowError:
            desk_raised = True
        phone_raised = False
        try:
            call_phone()
        except RuntimeError:
            phone_raised = True
        if desk_raised and phone_raised:
            return
        diffs.append(f"{label}: desktop raise {desk_raised}, probe raise {phone_raised}")

    for index, text in enumerate(DEVELOP_CASES):
        check_develop(f"develop[{index}]", text)
    try:
        extra = panel_strings()
    except Exception as exc:
        diffs.append(f"panel develop_payload: {type(exc).__name__}: {exc}")
        extra = []
    for index, text in enumerate(extra):
        check_develop(f"panel[{index}]", text)
    for index, (text, count) in enumerate(INT_CASES):
        check_ints(f"ints[{index}]", text, count)
    for index, text in enumerate(OVERFLOW_DEVELOP):
        check_both_raise(
            f"overflow-develop[{index}]",
            lambda text=text: parse_develop(text),
            lambda text=text: probe_text(args.probe, ["edit-grade-parse", "develop-file"], text),
        )
    for index, (text, count) in enumerate(OVERFLOW_INTS):
        check_both_raise(
            f"overflow-ints[{index}]",
            lambda text=text, count=count: _ints(text, count),
            lambda text=text, count=count: probe_text(args.probe, ["edit-grade-parse", "ints-file", str(count)], text),
        )
    return print_total(diffs)


if __name__ == "__main__":
    raise SystemExit(main())
