package com.framespik.c3.engine

import org.json.JSONObject
import kotlin.math.abs
import kotlin.math.hypot
import kotlin.math.max
import kotlin.math.min

/**
 * Face quality fields, ported from the desktop's utility/face_quality.py
 * (build_face_quality_fields and album_v3._minimal_gallery_fields). Same thresholds.
 */
object FaceQuality {
  private const val DET_MIN_CONF = 0.70
  private const val DET_MIN_FACE_DIM = 95.0
  private const val DET_MAX_YAW = 0.34
  private const val DET_MAX_ROLL = 0.28
  private const val REF_MAX_YAW = 0.26
  private const val REF_MAX_ROLL = 0.20
  private const val REF_MIN_SHARPNESS = 85.0

  fun frontalScore(yaw: Double, roll: Double): Double = 1.0 - min(1.0, (yaw / 0.34) * 0.6 + (roll / 0.28) * 0.4)

  fun bboxAspectOk(bw: Double, bh: Double, maxAspect: Double = 1.7): Boolean {
    if (bw <= 1e-6 || bh <= 1e-6) return false
    return max(bw / bh, bh / bw) <= maxAspect
  }

  /** Five landmarks (left eye, right eye, nose, left mouth, right mouth) form a plausible face. */
  fun topologyOk(k: FloatArray): Boolean {
    val lex = k[0].toDouble(); val ley = k[1].toDouble()
    val rex = k[2].toDouble(); val rey = k[3].toDouble()
    val nx = k[4].toDouble(); val ny = k[5].toDouble()
    val lmx = k[6].toDouble(); val lmy = k[7].toDouble()
    val rmx = k[8].toDouble(); val rmy = k[9].toDouble()
    val eyeDx = rex - lex
    if (eyeDx <= 1e-6) return false
    val eyeDist = hypot(eyeDx, rey - ley)
    if (eyeDist <= 1e-6) return false
    val eyeCy = (ley + rey) * 0.5
    val mouthCx = (lmx + rmx) * 0.5
    val mouthCy = (lmy + rmy) * 0.5
    if (!(eyeCy - 0.15 * eyeDist <= ny && ny <= mouthCy + 0.15 * eyeDist)) return false
    if (mouthCy <= eyeCy) return false
    if (!(min(lex, rex) - 0.35 * eyeDist <= nx && nx <= max(lex, rex) + 0.35 * eyeDist)) return false
    if (abs(mouthCx - (lex + rex) * 0.5) > 0.6 * eyeDist) return false
    val ratio = abs(mouthCy - eyeCy) / eyeDist
    if (ratio < 0.55 || ratio > 2.2) return false
    val mouthW = abs(rmx - lmx)
    return mouthW >= 0.25 * eyeDist && mouthW <= 1.8 * eyeDist
  }

  /** (yaw ratio, roll tangent) from the eyes and nose, or null. */
  fun pose(k: FloatArray): Pair<Double, Double>? {
    val eyeDx = (k[2] - k[0]).toDouble()
    val eyeDy = (k[3] - k[1]).toDouble()
    val eyeDist = hypot(eyeDx, eyeDy)
    if (eyeDist <= 1e-6) return null
    val eyeCx = (k[0] + k[2]) * 0.5
    val yaw = abs(k[4] - eyeCx) / eyeDist
    val roll = abs(eyeDy / (if (abs(eyeDx) > 1e-6) eyeDx else 1e-6))
    return yaw to roll
  }

  /**
   * The strict fields (desktop build_face_quality_fields), or null when the face fails the
   * strict gate; then [minimal] is used, as on the desktop.
   */
  fun strict(image: Rgb, box: FloatArray, score: Double, kps: FloatArray): JSONObject? {
    if (score < DET_MIN_CONF) return null
    val x1 = box[0].toDouble(); val y1 = box[1].toDouble(); val x2 = box[2].toDouble(); val y2 = box[3].toDouble()
    val bw = x2 - x1
    val bh = y2 - y1
    if (min(bw, bh) < DET_MIN_FACE_DIM) return null
    if (!bboxAspectOk(bw, bh)) return null
    if (!topologyOk(kps)) return null
    val (yaw, roll) = pose(kps) ?: return null
    if (yaw > DET_MAX_YAW || roll > DET_MAX_ROLL) return null
    val crop = faceCrop(image, x1, y1, x2, y2) ?: return null
    val sharpness = ImageMath.laplacianVariance(crop)

    fun nx(x: Float) = (x - x1) / max(bw, 1e-6)
    fun ny(y: Float) = (y - y1) / max(bh, 1e-6)
    val le = nx(kps[0]) to ny(kps[1])
    val re = nx(kps[2]) to ny(kps[3])
    if (!(le.first in 0.12..0.88 && re.first in 0.12..0.88 && le.second in 0.10..0.62 && re.second in 0.10..0.62)) {
      return null
    }

    val hh = crop.height
    val ww = crop.width
    val skinLh = ImageMath.skinFraction(crop.crop(0, (hh * 0.52).toInt(), ww, hh))
    val skinLc = ImageMath.skinFraction(crop.crop((ww * 0.22).toInt(), (hh * 0.58).toInt(), (ww * 0.78).toInt(), (hh * 0.98).toInt()))
    val eyes = eyePatchStats(crop, le, re)
    val isMaskLike = skinLh < 0.11 || skinLc < 0.09
    val isGlassesLike = (eyes.darkFrac > 0.50 && eyes.meanV < 82.0) || (eyes.skinEye < 0.055 && eyes.darkFrac > 0.35)
    val isGadget = isMaskLike || isGlassesLike
    val frontal = frontalScore(yaw, roll)
    val quality = 2.3 * frontal + 1.0 * min(1.0, sharpness / 240.0) + 0.8 * score +
      0.35 * min(1.0, min(bw, bh) / 260.0) + (if (!isGadget) 0.25 else 0.0)
    val isClean = !isGadget && yaw <= REF_MAX_YAW && roll <= REF_MAX_ROLL && sharpness >= REF_MIN_SHARPNESS
    return JSONObject()
      .put("detConf", score)
      .put("sharpness", sharpness)
      .put("faceMinDim", min(bw, bh))
      .put("yawRatio", yaw)
      .put("rollTan", roll)
      .put("skinLc", skinLc)
      .put("skinLh", skinLh)
      .put("isMaskLike", isMaskLike)
      .put("isGlassesLike", isGlassesLike)
      .put("isGadget", isGadget)
      .put("isCleanReference", isClean)
      .put("qualityScore", quality)
  }

  /** Desktop _minimal_gallery_fields: for a face that was embedded but failed the strict gate. */
  fun minimal(image: Rgb, box: FloatArray, score: Double, kps: FloatArray): JSONObject {
    val x1 = box[0].toDouble(); val y1 = box[1].toDouble(); val x2 = box[2].toDouble(); val y2 = box[3].toDouble()
    val bw = x2 - x1
    val bh = y2 - y1
    val (yaw, roll) = pose(kps) ?: (0.0 to 0.0)
    val sharpness = faceCrop(image, x1, y1, x2, y2)?.let { ImageMath.laplacianVariance(it) } ?: 0.0
    val quality = 2.3 * frontalScore(yaw, roll) + 1.0 * min(1.0, sharpness / 240.0) + 0.8 * score +
      0.35 * min(1.0, min(bw, bh) / 260.0)
    return JSONObject()
      .put("detConf", score)
      .put("sharpness", sharpness)
      .put("faceMinDim", min(bw, bh))
      .put("yawRatio", yaw)
      .put("rollTan", roll)
      .put("isGadget", false)
      .put("isCleanReference", false)
      .put("qualityScore", quality)
  }

  // img_bgr[y1:y2, x1:x2] with the desktop's clamping.
  private fun faceCrop(image: Rgb, x1: Double, y1: Double, x2: Double, y2: Double): Rgb? =
    image.crop(max(0, x1.toInt()), max(0, y1.toInt()), min(image.width - 1, x2.toInt()), min(image.height - 1, y2.toInt()))

  private class EyeStats(val darkFrac: Double, val meanV: Double, val skinEye: Double)

  private fun eyePatchStats(crop: Rgb, le: Pair<Double, Double>, re: Pair<Double, Double>): EyeStats {
    val h = crop.height
    val w = crop.width
    val eyeDx = abs(re.first - le.first)
    val rad = max(6.0, max(min(h, w) * 0.08, eyeDx * w * 0.35)).toInt()

    fun patch(cxN: Double, cyN: Double): Rgb? {
      val cx = (cxN * w).toInt()
      val cy = (cyN * h).toInt()
      val x1 = (cx - rad).coerceIn(0, w - 1)
      val y1 = (cy - rad).coerceIn(0, h - 1)
      val x2 = (cx + rad).coerceIn(0, w - 1)
      val y2 = (cy + rad).coerceIn(0, h - 1)
      if (x2 <= x1 || y2 <= y1) return null
      return crop.crop(x1, y1, x2, y2)
    }

    val stats = listOfNotNull(patch(le.first, le.second), patch(re.first, re.second)).map { p ->
      var dark = 0
      var sumV = 0.0
      p.pixels.forEach { px ->
        val r = (px shr 16) and 0xff
        val g = (px shr 8) and 0xff
        val b = px and 0xff
        val v = max(r, max(g, b))
        val mn = min(r, min(g, b))
        // OpenCV 8-bit HSV: S = 255 * (V - min) / V.
        val s = if (v == 0) 0 else Math.round(255.0 * (v - mn) / v).toInt()
        if (v < 60 && s < 110) dark += 1
        sumV += v
      }
      Triple(dark.toDouble() / p.pixels.size, sumV / p.pixels.size, ImageMath.skinFraction(p))
    }
    if (stats.size < 2) return EyeStats(1.0, 0.0, 0.0)
    return EyeStats(
      (stats[0].first + stats[1].first) * 0.5,
      (stats[0].second + stats[1].second) * 0.5,
      (stats[0].third + stats[1].third) * 0.5,
    )
  }
}
