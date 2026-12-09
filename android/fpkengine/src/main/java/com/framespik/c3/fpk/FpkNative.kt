package com.framespik.c3.fpk

/**
 * The native cull/edit engine (libfpkengine.so).
 *
 * A port of the desktop's photoCulling v5.0.3, checked against the desktop's own Python
 * (engine-tests/): imaging bit for bit, culling decisions identical.
 */
object FpkNative {
    init {
        System.loadLibrary("fpkengine")
    }

    /** Which engine and which desktop version it copies. */
    @JvmStatic
    external fun version(): String

    /**
     * One photo's imaging results as JSON (floats as hex floats), for checking the phone
     * against the desktop with engine-tests/check_report.py. Throws IOException when the
     * photo cannot be read.
     */
    @JvmStatic
    external fun imagingReport(path: String): String

    /**
     * As each photo arrives: the desktop's per-photo analysis and scene embedding, saved to
     * [recordPath] for the session cull. [modelsDir] holds the face models (face-*.fpkm or
     * det_10g / w600k_r50 / 2d106det .onnx) and, optionally, scene-embed.fpkm. Returns the
     * desktop's live row (JSON). Throws IOException when the models are missing or the photo
     * cannot be analysed.
     */
    @JvmStatic
    external fun cullAnalyze(photoPath: String, modelsDir: String, recordPath: String): String

    /**
     * The desktop's finish_session over saved records: bursts, RAW+JPEG twins, people, stars,
     * buckets, keep ranks. [optionsJson]: { strictness: "H"|"M"|"L" } or { duplicates, blinks,
     * focus }, plus shootType, detectDuplicates, detectEyes, detectBlur, detectHighlights.
     */
    @JvmStatic
    external fun cullSession(recordPaths: Array<String>, optionsJson: String): String

    /**
     * The demo app's As Shot develop: writes a JPEG at [outPath] and returns its settings JSON.
     * Kept until stage 4.5 brings the desktop's editing. Throws IOException when it cannot.
     */
    @JvmStatic
    external fun developPhoto(path: String, outPath: String): String

    /** The edit tables blob (engine-tests/gen/gen_edit_data.py). */
    @JvmStatic
    external fun setEditData(path: String)

    /** Event Auto in the desktop's order. Returns a JSON array of panels. */
    @JvmStatic
    external fun editAuto(photoPaths: Array<String>, eventDir: String, optionsJson: String): String

    /** Built-in presets from the edit-data blob. */
    @JvmStatic
    external fun editPresets(): String

    /** One imported .xmp, .lrtemplate or DNG preset. */
    @JvmStatic
    external fun editImportPreset(filePath: String): String

    /** Renders [panelJson] to [outPath]. [maxEdge] 0 keeps the opened size. */
    @JvmStatic
    external fun editRender(photoPath: String, panelJson: String, outPath: String, maxEdge: Int): String

    /** The XMP sidecar text for [panelJson]. */
    @JvmStatic
    external fun editSidecar(photoPath: String, panelJson: String): String

    /**
     * Full corrected JPEG (desktop write_corrected). edit_api does not export that
     * function yet, so the native side throws IOException("NOT-PORTED: ...").
     */
    @JvmStatic
    external fun editWriteCorrected(photoPath: String, panelJson: String, outPath: String): String

    /**
     * Debug builds only. Lists the fixed edit cases into [outDir]/manifest.json and does not
     * render. Release builds throw UnsupportedOperationException.
     */
    @JvmStatic
    external fun editSelfTest(inputDir: String, outDir: String): String
}
