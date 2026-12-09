# Editing port log

Desktop specification: `desktop-503` tag v5.0.3. Host compares were not run on this PC. There is no `fpk_probe` binary here. Every engine compare below is **NOT RUN**.

Floats in the probes that print bits use little-endian hex, the same bytes as `struct.pack('<f', v).hex()`. `styleSuggest` evidence is a Python float (float64) printed by `dumpJson`, not `<f>`.

## Step 1 — panel, curves, working space

Desktop:

- `working_space.py` decode/encode/luma/from_srgb/to_srgb at lines 36, 43, 49, 54, 62
- `curves.py` `parse_curve` 27, `spline_slopes` 57, `spline_table` 107, `parametric_points` 130, `curve_tables` 165
- `crs_settings.py` `panel_from_fields` 204, `read_packet` 289
- `edit_presets.py` `_preset_values` 141, `parse_xmp_preset` 163

C++: `crs_settings.cpp`, `edit_presets.cpp`, `edit_api.cpp` (`spaceProbe`, `curveProbe`), `edit_presets.cpp` `presetPanelJson`.

Probe: `fpk_probe edit-preset <file.xmp>`, `edit-space`, `edit-curve <text>`.

Compare: `engine-tests/compare_edit_step1.py --desktop --probe --presets`.

**NOT RUN.**

Unsure: `npy.h` `pyRound` is `snprintf` then `strtod`, which is the project's stand-in for Python `round` and is not proven equal. `working_space.cpp` does the sRGB transfer in float32; the desktop promotes with float64 scalars and then `.astype(np.float32)`. `night-blue` can gain an Adobe catalog UUID on a machine that has Adobe and Django; this phone has no catalog, so that profile stays empty.

## Step 2 — JPEG packet pad and fit

Desktop: `sidecars/jpeg_xmp.py` `read_packet` 82, `without_padding` 99, `_fit` 105.

C++: `jpeg_xmp.cpp` (`jpegReadPacket`, `jpegWithoutPadding`, `jpegFitPacket`).

Probe: `fpk_probe edit-jpegxmp read <jpeg> | pad <packet> | fit <packet>`, and `edit-xmp <panel.json> <photo>` which calls `sidecarText`.

Compare: `engine-tests/compare_edit_step2.py`. It checks pad and fit on one packet. It does not compare a full `develop_crs` sidecar.

**NOT RUN.**

Not ported: `jpeg_xmp.py` `write_packet` line 192 (APP1 replace, EXIF orientation, MPF shift). A partial writer would not be the desktop file.

Unsure: `jpegFitPacket` copies the `std::string` bytes. The desktop does `packet.encode('utf-8')`. The step 2 packet is ASCII, so those are the same bytes. `xmp_write.cpp` `packet` was not re-audited field by field against `xmp_write.py` `develop_crs` line 431.

## Step 3 — one composed table

Desktop: `lr_response.py` `compose` 386. Stages are `(key, value)`.

C++: existing `compose` / `writeComposedLut` in `edit_api.cpp`. No new table math this step.

Probe: `fpk_probe edit-compose <edit-data.bin> <stages.json> <out.f32>`.

Compare: `engine-tests/compare_edit_step3.py`. One stage, `Contrast2012` at 20, bytes against `lut.tiles`.

**NOT RUN.**

Unsure: the phone table comes from `edit-data.bin`. The desktop `load()` reads `lightroom_response.npz`. They match only if the blob was generated from that npz. This script does not check every slider.

## Step 4 — apply_grade on one JPEG

Desktop: `grade.py` `apply_grade` 112. Output rounding in that function is `np.rint`.

C++: existing `grade.cpp` `applyGrade`. The probe loads `edit-data.bin` first so the measured table can run.

Probe: `fpk_probe edit-grade <edit-data.bin> <photo> <panel.json> <out.px>`.

Compare: `engine-tests/compare_edit_step4.py --photos <folder>`. Panel is `{"exposure": 10, "strength": 100}`. Prints the count of pixels that differ, the max absolute difference, and `op: grade.apply_grade`.

**NOT RUN.**

Unsure: grain in `grade.cpp` is not NumPy's `default_rng`. This panel does not ask for grain. Masks, lens, and profile LUTs inside `apply_grade` were not re-read line by line in this run.

## Step 5 — dehaze

Desktop: `local_ops.py` `dehaze` 279. Amount is Lightroom's -1..1.

C++: existing `local_ops.cpp` `dehaze`.

Probe: `fpk_probe edit-dehaze <edit-data.bin> <out.f32>`. Fixed 8×8 float32 ramp, amount 0.5, space `srgb`.

Compare: `engine-tests/compare_edit_step5.py`.

**NOT RUN.**

Not ported: `lc_render.py` (416 lines) has no C++ file. The engine path inside `grade.cpp` is not a line-by-line copy of `lc_render.py`, so this step does not claim that file.

## Step 6 — open a JPEG

Desktop: `edit_source.py` `open_for_edit` 79. A non-RAW file is `open_rgb`.

C++: existing `edit_source.cpp` `openForEdit`. JPEG returns `CV_8UC3`.

Probe: `fpk_probe edit-open <photo> <out.px>`.

Compare: `engine-tests/compare_edit_step6.py --photos <folder>`.

**NOT RUN.**

Not ported here: `edit_profiles.py` and `edit_styles.py` are earlier files. This probe does not apply a style. RAW is step 7.

## Step 7 — RAW develop

Desktop: `camera_raw/pipeline.py` `develop` line 170 (file is 175 lines). `raw_decode.py` `decode` line 76 (file is 82 lines). Also unread as a whole: `baseline.py` 131 lines, `color_spec.py` 121, `dcp.py` 257, `looks.py` 44, `measure.py` 103, `temperature.py` 89, `tone.py` 89.

C++: `camera_raw/raw_decode.cpp` and `pipeline.cpp` still throw `raw_decode::decode`. They were not filled in.

Probe: `fpk_probe edit-raw <photo>` prints `NOT-PORTED` and does not decode.

Compare: `engine-tests/compare_edit_step7.py` treats that line as one difference.

**NOT RUN** until the probe binary exists. Reason the port was skipped: a partial develop would not be the desktop pipeline.

## Step 8 — people mask and portrait

Desktop: `portrait.py` `apply_portrait` 80 (file 350 lines). `subject_matte.py` (113 lines) uses the face list. `scene_map.py` line 33 names `people-parts-256.onnx`.

C++: `subject_matte.cpp` still runs GrabCut only when a face list is passed in. `portrait::detect_faces` does not exist, so that list is empty. No `portrait.cpp`.

Probe: `fpk_probe edit-matte` prints `NOT-PORTED`.

Compare: `engine-tests/compare_edit_step8.py`.

**NOT RUN** until the probe exists. Reason: GrabCut without the desktop face boxes is a different mask. OpenCV's GrabCut seed was not reproduced because the call is not reached.

## Step 9 — event memory and style suggest

Desktop, ported:

- `event_memory.py` `load` filter via `_current` 43 and `load` 54, `peers` 84, `scene_light` 117, `balance_anchor` 141, `skin_anchor` 149, `finish_anchor` 161
- `style_memory.py` `residual` 106, `suggest` 142

C++: `event_memory.cpp`, `style_memory.cpp`. `sameCast` replaces an existing key, matching `dict(row, sameCast=...)`.

Probe: `fpk_probe edit-event peers|scene <json> <name> <light> <stamp|-> <cast x,y|->`, and `balance|skin|finish <rows.json>`. `fpk_probe edit-style residual <edit.json> <base.json> [1]` and `suggest <store.json> <features.json> <light> [skip]`.

Compare: `engine-tests/compare_edit_step9.py`.

**NOT RUN.**

Not ported:

- `event_memory.py` `record` 66. It writes `json.dumps` bytes. `dumpJson` uses different separators and prints some whole floats as integers, so a file written here would not match.
- `style_memory.py` `learn` 120 and `summary` 175. `auto_settings.py` `note_scene` 2177, `warm_scene_maps` 2156, `auto_values` 1917 (file is 2032 lines). `auto_settings.cpp` still throws. `autoEvent` still sorts by name and then throws. The sort was not changed.
- `scene_map.cpp` `sceneRecall` still returns an empty mat. `auto_color.py` (208 lines) was not wrapped, because `_finish` calls `apply_portrait`.

Unsure: `statistics.median` of an even count is the average of the two middle values. The C++ does that in double. `suggest` evidence is a double sum of `exp`. Comparing it with `1e-9` may fail on the last bits. The probe's `optional()` uses two function-local static `Json` objects, one for a stamp and one for a cast. One peers call uses each once.

## Step 10 — write_corrected

Desktop: `auto_color.py` `write_corrected` 230, `_finish` 221, `corrected_preview` 192. Full JPEG is Pillow quality 95 with the source EXIF when the source is not RAW (`auto_color.py` 249).

C++: no `auto_color.cpp`. `renderEdit` is an earlier JPEG path and is not this function.

Probe: `fpk_probe edit-corrected` prints `NOT-PORTED`.

Compare: `engine-tests/compare_edit_step10.py`.

**NOT RUN** until the probe exists. Reason: `write_corrected` calls `open_for_edit`, optional tone fixes, and `_finish`, and `_finish` calls `apply_portrait` before `apply_grade`. Portrait is not translated, so a JPEG writer here would not be the desktop file.

## Step 11 — app

No screen was turned on. `src/screens/Edit/index.jsx` still shows `editUnavailable`. `src/i18n/en.js` still says edits are not uploaded. `Engine.kt` `developOne` is empty. `uploadPhoto` still sets `edits` to `not available` and does not send `edit.json`, `.xmp`, or `edit.jpg`.

`renderEdit` in `Engine.kt` can still write those files if something calls it. The Edit screen does not call it. `editSelfTest` still lists cases and does not render.

Compare: `engine-tests/compare_edit_step11.py` checks those three refusals in source. Run on this PC:

```
py -3.12 engine-tests/compare_edit_step11.py --desktop desktop-503/resources/django --probe NOT-RUN --presets C:\fpk\testshots
TOTAL differences: 0
op: Edit screen and upload stay unavailable; device self-test NOT RUN
```

The device checklist (FTP, cull, settings, restart) is **NOT RUN**. No phone was attached.

## Step 12 — build

Commands run on this PC, from `framespik_demo_app`:

- `npm ci` — added 899 packages. Exit 0. The audit notice was not followed (`npm audit fix --force` was not run).
- `npx eslint src` — exit 0, no findings.
- From `android`, `JAVA_HOME` = Android Studio JBR, `GRADLE_USER_HOME` = `C:\g`: `.\gradlew.bat assembleDebug -PreactNativeArchitectures=arm64-v8a`. Exit 0. `BUILD SUCCESSFUL in 4m 13s`. `fpkengine:buildCMakeDebug[arm64-v8a]` ran, and the debug `build.ninja` compiles `event_memory.cpp`, `jpeg_xmp.cpp`, and `style_memory.cpp` into `libfpk_core.a`.

Debug APK: `android/app/build/outputs/apk/debug/app-debug.apk`, 133,207,400 bytes. The zip has no `edit-data` entry and no `index.android.bundle`. This debug APK does not contain the JavaScript bundle. It was not installed.

`compare_edit_step12.py` printed:

```
debug apk bytes: 133207400
TOTAL differences: NOT RUN
op: no phone install and no pixel compare
```

Host compares for steps 1–10 stay **NOT RUN**. There is no `fpk_probe` binary on this PC. Release signing stays the debug keystore.

## Files not to treat as compared

`grade.cpp`, `lr_response.cpp`, `local_ops.cpp`, `adobe_tables.cpp`, `panel.cpp`, `xmp_write.cpp`, `edit_source.cpp`, `edit_profiles.cpp`, `edit_styles.cpp` existed before this run. Steps 3–6 only add probes. A probe script printing `TOTAL differences` on a machine with `fpk_probe` is the check. This PC did not run one.
