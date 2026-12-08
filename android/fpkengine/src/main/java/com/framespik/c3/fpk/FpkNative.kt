package com.framespik.c3.fpk

/**
 * The native cull/edit engine (libfpkengine.so).
 *
 * 4.1 imaging, 4.2 per-photo analysis, 4.3 whole-shoot judging, 4.5 As Shot develop.
 * Checked against the desktop's photoCulling v5.0.3. Imaging stays bit for bit;
 * eye scores and the sensor develop follow the same rules and are not bit-exact.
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
     * Stage 4.2. Technical gates plus eyelid scores from `facesJson` (the face-scan document,
     * or "{}" when the photo has no scan). Always returns JSON; a file that will not decode
     * is reported inside it rather than thrown.
     */
    @JvmStatic
    external fun analyzePhoto(path: String, facesJson: String): String

    /**
     * Stage 4.3. `photosJson` is an array of analyzePhoto objects with id, camera and an
     * optional userRole. Returns the session: stars, roles, buckets, burst winners.
     */
    @JvmStatic
    external fun judgeSession(photosJson: String): String

    /**
     * Stage 4.5. Writes a JPEG at `outPath` (As Shot white balance, a light exposure
     * correction) and returns the edit settings JSON. Throws IOException when it cannot.
     */
    @JvmStatic
    external fun developPhoto(path: String, outPath: String): String
}
