# Desktop v5.0.3 edit call graph

Read-only references are `desktop-503` (`resources/django/photoCulling` and
`resources/react/src`). Line numbers are that tree. This is the spec. Do not reorder it.

The phone Edit screen stays the "not available" notice until `editRender` compares at 0.
`editSelfTest` only lists cases. It does not call this graph.

## Preset or slider change, to a preview

1. `ColorStep.jsx:771` builds the request key from `engineGrade`, `curvePayload`, and
   `developPayload` (`helpers.js:430`, `helpers.js:766`, `helpers.js:469`).
2. `ColorStep.jsx:378` calls `autoColorPreview` (`api/local/photoCulling.js:186`), which posts
   `/color-preview/`.
3. `sessions.py:1756` `_render_color` parses that body and calls `corrected_preview`
   (`auto_color.py:192`).
4. `corrected_preview` calls `open_for_edit` (`edit_source.py:79`). A JPEG is `open_rgb`.
   A RAW whose look is not an in-camera base calls `camera_raw.pipeline.develop`
   (`pipeline.py:170`). No Adobe profile on the machine returns None, and the embedded preview
   is used (`edit_source.py:96`).
5. With no retouch fixes, `_finish` (`auto_color.py:221`) calls `apply_grade`
   (`grade.py:112`) with the grade, curve, and develop from the panel.
6. `apply_grade` parses develop (`grade.py:845`) and the curve (`curves.py:27`), builds curve
   tables (`curves.py:165`), then asks `lr_response` for a measured group (`grade.py:137`).
   When every stage is covered, `_measured_develop` (`grade.py:188`) runs. Otherwise
   `_engine_develop` (`grade.py:239`) runs the engine stages (`lc_render.py:379`, `local_ops.py`,
   `adobe_tables`, curves).
7. After that path: grain soften and detail when measured (`local_ops.py:584`, `local_ops.py:536`),
   noise, lens, masks (`grade.py:1424`), geometry, vignette, grain. Output is
   `np.rint` of the float image times 255 (`grade.py:184`).
8. The preview response is those pixels as JPEG. The same panel numbers go to
   `develop_crs` (`xmp_write.py:431`) when a sidecar is written (`sessions.py:1322`).

`panel_to_engine` (`panel.py:388`) is the one function that turns a saved panel into
`(grade, curve, develop)` for `apply_grade`. `sessions.py:1266` `_engine_inputs_for` uses it
for a per-photo edit, else a saved edit, else XMP, else the session grade.

## Preset or slider change, to the file on disk

`sessions.py:1885` `_run_color_session` walks the photos in order. For each one,
`_engine_inputs_for` then `write_corrected` (`auto_color.py:230`): `open_for_edit`, optional
tone fixes, `_finish` → `apply_grade`, then Pillow `save` JPEG quality 95 with the source EXIF
when the source is not RAW (`auto_color.py:249`).

## Auto on an event

`auto_event.py:142` `_run`:

1. `auto_settings.note_scene` for every photo (`auto_settings.py:2177`, `auto_event.py:164`).
2. `auto_settings.warm_scene_maps` once (`auto_settings.py:2156`, `auto_event.py:170`).
3. `event_memory.load` (`event_memory.py:54`, `auto_event.py:173`).
4. Sort by that memory's time, then by file name (`auto_event.py:174`).
5. For each photo that is not already hand-edited, `auto_settings.auto_values`
   (`auto_settings.py:1917`, `auto_event.py:197`). The profile already on the row is passed in.
   The stored edit is `{strength: 100, whiteBalance: asShot, profile: color}` plus
   `result['values']` (`auto_event.py:199`).

Inside `auto_values`, in this order:

1. `camera_exposure` (`auto_settings.py:1940`), then `apply_grade` on the small image when that
   exposure is non-zero (`auto_settings.py:1942`).
2. `read_scene` (`auto_settings.py:1950`).
3. Scene map via `_read_map` (`auto_settings.py:1958`). `style_memory` is not loaded yet.
4. `event_memory.load` again (`auto_settings.py:1970`), then `balance` with the scene anchor
   (`auto_settings.py:1975`).
5. Tone, colour, polish, finish anchor, skin (`auto_settings.py:1977`–`1999`).
6. `style_memory.suggest` (`auto_settings.py:2007`). `style_memory.load` is `style_memory.py:72`.
7. One natural render, then a second only when the clip or lift check misses
   (`auto_settings.py:2018`).
8. `subject_masks` (`auto_settings.py:1071`, called at `auto_settings.py:2059`). People-parts is
   the scene-map model (`scene_map.py:33`, `people-parts-256.onnx`). `apply_portrait`
   (`portrait.py:80`) runs later, inside `_finish` (`auto_color.py:223`), before `apply_grade`.
9. Place colours and `_finish_natural` (`auto_settings.py:2116`).
10. `edit_styles.apply_style` for every style (`auto_settings.py:2122`). The returned `values`
    are `looks[style]`.
11. `event_memory.record` (`event_memory.py:66`, `auto_settings.py:2132`).

Pixels for that panel are not written inside `auto_values`. They come from the preview or
`write_corrected` path above, using `panel_to_engine` on `result['values']`.

## XMP

`develop_crs` (`xmp_write.py:431`) builds the `crs:` fields. `jpeg_xmp.py:192` `write_packet`
puts a packet into a JPEG. The byte compare for step 2 is `develop_crs` plus the packet
`jpeg_xmp` writes, against the desktop functions on the same panel.
