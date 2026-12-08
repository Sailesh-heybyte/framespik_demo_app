# engine-tests

Checks the phone's native engine (`android/fpkengine/src/main/cpp`) against the desktop's own
Python (photoCulling **v5.0.3**), on the same inputs. Pixels must be identical and numbers equal
bit for bit, unless a check says otherwise.

## What is checked (stage 4.1, imaging)

| Desktop function | Phone (C++) | Result |
|---|---|---|
| `open_image.open_rgb`, `decode.decode_thumb`, `decode.decode_for_analysis` | `openRgb`, `decodeThumb`, `decodeForAnalysis` | identical pixels |
| Pillow `resize` / `reduce` / `thumbnail` / `transpose` / `convert('L')` (all filters, reducing gaps) | `PilImage` (Pillow's own Resample.c / Reduce.c) | identical pixels |
| `decode.gray_u8`, `laplacian_var`, `luma_stats` | `grayU8`, `laplacianVar`, `lumaStats` | bit-exact |
| `hashes.content_key`, `ahash64`, `dhash64`, `color_signature` | same names | bit-exact |
| numpy `sum` / `mean` / `var` / `std` (pairwise, buffered) | `numpySum…` | bit-exact |
| `exif_read.read_exif`, `_light_source_kelvin`, `scan.file_name_index` | `readExif`, `lightSourceKelvin`, `fileNameIndex` | identical |
| `orientation.*` (compose, split, source orientation) | `orientation.cpp` | identical |
| `embed.preprocess` and the tail of `embed.embed_batch` | `embedPreprocess`, `embedFromHidden` | bit-exact |
| `face_crop.face_crop_jpeg` | `faceCropJpeg` | identical JPEG bytes |

Test files: synthetic JPEGs covering Sony α7 IV size, all 8 orientations, progressive, 4:4:4,
sRGB- and Adobe RGB-tagged, grayscale, CMYK, XMP-only orientation and full EXIF.
**Real RAW (ARW) files are not checked yet**: they need the test shoot (`--photos`).

Stages 4.2–4.5 (eyes, bursts, stars, As Shot develop) are not in this probe. They follow the desktop rules, but they are not bit-exact: eye scores use the phone's face landmarks, bursts have no DINOv2 embedding, and RAW develop is LibRaw half-size sRGB with camera white balance rather than the desktop DCP pipeline.

Not checked bit for bit, by nature:
- `color_corr` and embedding `cosine`: numpy runs these through BLAS, whose summing order
  depends on the CPU (differences around 1e-15).
- The model runs themselves (ONNX Runtime): float results differ slightly between a PC and a
  phone CPU. Everything before and after the model is bit-exact.

## Run

Build OpenCV 4.13.0 (core, imgproc, imgcodecs; `-DWITH_IPP=OFF`, as on a phone), then:

```
cmake -S engine-tests -B build/engine-tests -DOpenCV_DIR=<opencv>/lib/cmake/opencv4
cmake --build build/engine-tests
python engine-tests/compare_imaging.py --desktop <desktop v5.0.3>/resources/django \
    --probe build/engine-tests/fpk_probe [--photos <folder of camera files>]
```

The Python must have the desktop's pins: numpy 2.4.4, pillow 12.2.0,
opencv-python-headless 4.13.0.92, rawpy 0.27.0.

## Checking the phone itself

Every file the phone receives gets `analysis/<file>.imaging.json` in its event folder,
written by the native engine. Copy one, with the same photo, and run:

```
python engine-tests/check_report.py --desktop <desktop v5.0.3>/resources/django \
    --photo DSC01234.ARW --report DSC01234.ARW.imaging.json
```

`identical` means the phone computed exactly what the desktop computes.
