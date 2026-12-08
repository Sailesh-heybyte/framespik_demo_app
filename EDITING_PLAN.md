# Framespik C³: on-phone editing, identical to desktop v5.0.3: plan and Cursor prompt

Paste everything below the line into Cursor. It replaces section 4 of CURSOR_HANDOFF.md
(sections 0–3 there still apply: rules, locations, what is done, how to verify).

---

## 0. Goal and what "same as desktop" means

The phone must produce what desktop v5.0.3 produces for the same photo and the same request
(Auto on an event, a preset, slider moves):

1. **Panel values** (every slider, curve, HSL, grading, profile, crop, masks): identical.
   They are numbers chosen by code, so they can and must match exactly (floats within 1e-9).
2. **XMP sidecar** (`develop_crs`, `jpeg_xmp`): byte-identical. This is what Lightroom reads, so
   with 1 and 2 matching, the photographer's Lightroom result is identical by construction.
3. **Rendered JPEG** (preview and `write_corrected` output): identical pixels, or at most ±1
   (8-bit) on fewer than 0.1% of pixels, each case explained (see 2.3). JPEG bytes identical when
   the pixels are identical (same libjpeg-turbo, Pillow's encoder settings: `encodeJpegLikePillow`
   from 4.1 already does this).

Rules from the owner still apply (CURSOR_HANDOFF.md section 0), including NOT RUN reporting and
no git commits.

## 1. What the desktop editor uses (checked in v5.0.3)

`services/cullGrade/editing/*`, `editing/camera_raw/*`, `sidecars/*` import only **numpy, OpenCV
(cv2), Pillow** and the standard library (json, re, hashlib, zlib, struct, math, statistics).
No SciPy and no scikit-image. That is why an exact port is possible:

| Desktop | Phone | How it stays identical |
|---|---|---|
| cv2 (4.13.0.92 wheel) | OpenCV 4.13 (prefab `opencv_java4` on Android, source build on host) | same version; see 2.3 for float paths |
| Pillow 12.2.0 | vendored Pillow C files (`third_party/pillow`, already used for Resample/Reduce) | add any further Pillow C routine the editor calls (e.g. `Image.composite`, `ImageFilter`), vendored, not rewritten |
| numpy 2.4.4 | `fpk/culling/npy.h` (pairwise sums, NEP50 dtypes, `np.round` half-even, interp, percentile, median) | extend it; never use `std::accumulate` where numpy sums pairwise |
| np.linalg.inv / solve / lstsq | small fixed-size double maths (Eigen-free, write the 3×3 / n×n solve the same way LAPACK pivots, or use OpenCV `cv::solve` with DECOMP_LU and compare) | results within 1e-12; decisions identical |
| LibRaw via rawpy 0.27 | LibRaw 0.22.1 (already built, bit-exact in 4.1) | same `rawpy` parameters → same LibRaw calls |
| ONNX (people-parts, faces) | `fpk/models/ort_session` + `fpk/faces` (done) | same session options as the desktop |
| `cv2.CascadeClassifier` | OpenCV `CascadeClassifier` | ship the exact XML the desktop loads (from the cv2 wheel's `cv2/data/`), byte-identical |

OpenCV calls used (count): GaussianBlur 36, resize 25, cvtColor 15, remap 4, ellipse 4,
connectedComponentsWithStats 4, boxFilter 3, blur 3, morphologyEx 2, dilate 2, bilateralFilter 2,
warpPerspective, warpAffine, medianBlur, kmeans, grabCut, getGaussianKernel, erode,
connectedComponents, Laplacian, rectangle, imread, imwrite.

## 2. Architecture

### 2.1 Native (C++), `android/fpkengine/src/main/cpp/fpk/editing/`
One file pair per desktop module, same name, same function names (camelCase), same order of
operations, same dtypes:
`working_space, curves, crs_settings, edit_presets, edit_styles, edit_profiles, adobe_tables,
lr_response, local_ops, lc_render, grade, panel, portrait, subject_matte, scene_map, auto_color,
auto_settings, event_memory, style_memory, edit_source, camera_raw/{raw_decode, dcp, baseline,
temperature, tone, looks, measure, color_spec, pipeline}, xmp_write, jpeg_xmp`.
`edit_api.cpp` is the only entry layer (JSON in, JSON out). Keep camera_raw files at most 7 folders
below the repo root for tooling (they are fine where they are).

Data: `edit-data.bin` (made by `engine-tests/gen/gen_edit_data.py` from v5.0.3's
`lightroom_response.npz`, `preset_tables.npz`, `local_tuning.json`, `presets/*.xmp`), loaded by
`edit_blob.cpp`, downloaded by `EditData.kt` (SHA-256 checked). Before hosting: list every array
with size and the desktop function that reads it, and drop arrays no 5.0.3 code path reads, then
regenerate (smaller download). Report the final size and SHA-256 to the owner; the owner chooses the
host (needs HTTPS and files over 100 MB; Vercel cannot serve this). Until then `adb push` it.

### 2.2 The call graph to follow (desktop v5.0.3)
- **Auto on an event** (`services/auto_event.py`): `note_scene` for every photo → `warm_scene_maps`
  → `event_memory.load` → photos in time-then-name order → `auto_values` each
  (`read_scene`, `balance`, `camera_exposure`, `subject_masks`, portrait, style) → panel →
  `event_memory.record`.
- **Preset / sliders**: UI `engineGrade` + `developPayload` → `apply_grade(image, grade, curve,
  develop)` → measured Lightroom tables (`lr_response`) when they cover every stage, else the engine
  stages (`lc_render`, `local_ops`, `adobe_tables`, curves) → pixels.
- **Source**: `edit_source.open_for_edit` (JPEG as is; RAW through `camera_raw.pipeline.develop`
  with the camera's Adobe-standard rendering).
- **Outputs**: `xmp_write.develop_crs` (sidecar), `auto_color.write_corrected` (full JPEG with EXIF
  and sRGB profile carried over).
Write the graph down in `engine-tests/EDIT_CALLGRAPH.md` with file:line references before coding.

### 2.3 Where pixels can differ, and the rule for each
- **8-bit OpenCV ops** (GaussianBlur/resize/cvtColor/boxFilter on CV_8U): fixed-point, identical on
  x86 and ARM. Must be identical.
- **Float OpenCV ops and numpy transcendentals** (`np.exp/log/power/arctan2` use SIMD kernels on the
  desktop CPU; ARM uses different code): last-bit float differences, which can flip an 8-bit value
  by 1 after quantisation. Allowed: ±1 on < 0.1% of pixels, per test image, with the op named.
  Not allowed: any systematic shift, any 2+ difference, any different decision (mask, branch, slider).
- **Compile flags**: keep `-ffp-contract=off` (no fused multiply-add) for all of `fpk/`.
- **cv2.kmeans / grabCut** use OpenCV's RNG: find how the desktop seeds them (`cv2.setRNGSeed`,
  or the default state of a fresh thread) and reproduce that state exactly before each call.
- **Threads**: the desktop uses threads in places; the phone must produce the same result
  regardless of order (results keyed by photo, merged in the desktop's order).

### 2.4 Kotlin / React Native
- `FpkNative.kt` + `jni/fpk_jni.cpp`: `setEditData(path)`, `editAuto(photoPaths, eventDir, optionsJson)`,
  `editPresets()`, `editImportPreset(path)`, `editRender(photo, panelJson, out, maxEdge)`,
  `editSidecar(photo, panelJson)`, `editWriteCorrected(photo, panelJson, out)`.
- `Engine.kt`: an edit queue like `cullOne` (single worker, per-photo, results to
  `edits/<id>.jpg`, `analysis/<id>.edit.json`, `analysis/<id>.xmp`); Auto runs as an event in the
  desktop order; progress through the `edit` event.
- `C3EngineModule.kt` / `NativeC3Engine.ts`: run Auto (scope keepers/all, strength), list/import
  presets (Android document picker for .xmp/.lrtemplate/.dng), apply preset to one/selection, set
  panel, render preview, copy/paste settings.
- Screens: rebuild `src/screens/Edit/` from desktop `ColorStep.jsx`, `EditSliders.jsx` +
  `editSliders/*`, `PresetMenu.jsx`, `colorStep/*`: same groups, ranges, defaults, labels, order.
  Rules come from `src/edit/desktopEditRules.js` (generated, checked by `compare_edit_rules.js`).
  One component per file, tokens for colours, English only. **Bring the screen back only when
  `editRender` passes its compare**; until then it stays the "not available yet" notice.
- Upload (4.6): send `edit.json`, `.xmp` and the edited JPEG only for photos whose edit exists.

## 3. Verification: two levels, both required

### 3.1 Host (fast loop), WSL2 Ubuntu
`wsl --install -d Ubuntu` (owner approves admin + restart). In WSL: venv with the desktop pins
(numpy 2.4.4, pillow 12.2.0, opencv-python-headless 4.13.0.92, rawpy 0.27.0, onnxruntime 1.23.2,
insightface 0.7.3), OpenCV 4.13 from source (core, imgproc, imgcodecs, objdetect for the cascade;
IPP **off**), then `cmake -S engine-tests -B build/et && cmake --build build/et -j`.
First prove the setup: `compare_imaging.py`, `compare_analyze.py`, `compare_session.py`,
`compare_rules.js` → 0 differences. Then for each module: a `fpk_probe edit-<thing>` command and a
`compare_edit_<thing>.py` that imports the **desktop's own module** from the v5.0.3 worktree, runs
both on the same input, and prints `TOTAL differences: N` (plus max/percent pixel diff for images).

### 3.2 Device (the real target, ARM)
Add a debug-only JNI `editSelfTest(inputDir, outDir)` that runs a fixed list of cases (each test
photo × Auto, each of the 10 test presets + 5 built-ins, at strength 100 and 50, JPEG and CR3) and
writes panel JSON, XMP text and PNG renders. On the PC, `engine-tests/golden_edit.py` (run in
`C:\fpk\edit-venv`, desktop pins) produces the same files from the desktop code, and
`compare_device.py` compares after `adb pull`. This is the final word: parity on the phone, not just
on the host. Report its output for every stage.

## 4. Order of work (one step per session; a step is done only at 0 differences / allowed tolerance)

0. Setup: WSL2 host build; prove 4.1–4.4 still at 0. Device self-test skeleton working.
1. **Verify what already exists** (written but never compared): `working_space`, `curves`,
   `crs_settings`, `edit_presets` (all 10 test presets + 5 built-ins → panel JSON identical).
2. `panel` (`develop_payload`) + `xmp_write` + `jpeg_xmp` → sidecar bytes identical for every preset.
   (With 1+2 done, Lightroom output already matches desktop.)
3. `lr_response` + `adobe_tables` → composed tables identical (bit-exact float32).
4. `grade.apply_grade` on JPEGs, table path → pixels.
5. `local_ops`, `lc_render` (engine stages path) → pixels.
6. `edit_profiles`, `edit_styles`, `edit_source` (JPEG) → pixels.
7. `camera_raw/*` + `edit_source` RAW → developed base identical, then RAW + presets → pixels.
8. `subject_matte` (people-parts.fpkm), `portrait` → masks identical, pixels.
9. `scene_map`, `event_memory`, `style_memory`, `auto_color`, `auto_settings` → Auto panel values
   identical **as an event** (Sony set, CR3 set, mixed), then pixels.
10. `write_corrected` → full JPEG files identical (EXIF, ICC, encoder settings).
11. App: queue, JNI, Edit screen rebuilt, upload of edits; device self-test all green; phone
    checklist (receive → cull → Auto on keepers → preset → slider → upload) with results.
12. Build: `npm ci`, `npx eslint src`, `.\gradlew.bat assembleDebug -PreactNativeArchitectures=arm64-v8a`,
    install, report APK size. Release signing needs the owner's own keystore (never committed);
    until then release stays debug-signed and is for testing only.

## 5. Report format (every session)
Files changed · commands run · exact compare output (`TOTAL differences`, max pixel diff, % pixels
differing, which op) · device self-test output · anything NOT RUN · next step. No claim of parity
without the output that proves it.
