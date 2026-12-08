package com.framespik.c3.engine.culling

import com.framespik.c3.engine.ImageMath
import com.framespik.c3.engine.Rgb
import kotlin.math.max
import kotlin.math.min
import kotlin.math.sqrt

/** Subject vs background focus (desktop subject.py thresholds). */
object SubjectFocus {
  const val SHARP_REFERENCE = 180.0
  const val SHARP_RANK_TOP = 900.0
  const val FLAT_STD = 6.0
  const val MISS_RATIO = 1.8
  const val MISS_SUBJECT_MAX = 0.42
  const val SUBJECT_TOP_PERCENTILE = 92.0
  private const val SALIENCY_EDGE = 64
  const val FACE_BOX_PAD = 0.12

  fun unitSharp(value: Double): Double = max(0.0, min(1.0, value / SHARP_REFERENCE))

  fun rankSharp(value: Double): Double {
    val raw = max(0.0, value)
    if (raw <= SHARP_REFERENCE) return raw / SHARP_REFERENCE
    val climb = (raw - SHARP_REFERENCE) / (SHARP_RANK_TOP - SHARP_REFERENCE)
    return 1.0 + 0.35 * min(1.0, climb)
  }

  data class FaceBox(val nx1: Double, val ny1: Double, val nx2: Double, val ny2: Double, val area: Double, val isMain: Boolean = false)

  fun faceBoxFrom(faces: List<FaceBox>, width: Int, height: Int): IntArray? {
    val best = mainFace(faces) ?: return null
    var x1 = best.nx1 * width
    var y1 = best.ny1 * height
    var x2 = best.nx2 * width
    var y2 = best.ny2 * height
    val boxW = x2 - x1
    val boxH = y2 - y1
    if (boxW < 4 || boxH < 4) return null
    x1 -= boxW * FACE_BOX_PAD
    x2 += boxW * FACE_BOX_PAD
    y1 -= boxH * FACE_BOX_PAD
    y2 += boxH * FACE_BOX_PAD
    x1 = max(0.0, min(width - 1.0, x1))
    y1 = max(0.0, min(height - 1.0, y1))
    x2 = max(x1 + 1.0, min(width.toDouble(), x2))
    y2 = max(y1 + 1.0, min(height.toDouble(), y2))
    if (x2 - x1 < 8 || y2 - y1 < 8) return null
    return intArrayOf(x1.toInt(), y1.toInt(), (x2 - x1).toInt(), (y2 - y1).toInt())
  }

  fun analyzeFocus(rgb: Rgb, faces: List<FaceBox>?, frameLaplacian: Double?): Map<String, Any?> {
    val gray = toGray(rgb)
    val w = rgb.width
    val h = rgb.height
    val box = if (!faces.isNullOrEmpty()) faceBoxFrom(faces, w, h) else null
    val report = focusReport(gray, w, h, box, frameLaplacian)
    report["focusRegion"] = if (box != null) "face" else "salient"
    return report
  }

  fun focusReport(
    gray: IntArray,
    width: Int,
    height: Int,
    box: IntArray?,
    frameLaplacian: Double?,
  ): MutableMap<String, Any?> {
    val whole = frameLaplacian ?: regionSharpness(gray, width, height, 0, 0, width, height)
    var useBox = box
    if (useBox == null) {
      useBox = subjectBox(gray, width, height)
    }
    if (useBox == null) {
      val unit = unitSharp(whole)
      return mutableMapOf<String, Any?>(
        "subjectFound" to false,
        "subjectBox" to null,
        "subjectSharpRaw" to whole,
        "subjectSharp" to unit,
        "backgroundSharp" to unit,
        "focusRatio" to 1.0,
        "subjectCoverage" to 0.0,
        "missedSubjectFocus" to false,
        "wholeFrameSoft" to (unit < 0.12),
      )
    }
    val (x, y, bw, bh) = useBox
    val subjectRaw = regionSharpness(gray, width, height, x, y, bw, bh)
    var bgRaw = 0.0
    val outside = mutableListOf<Int>()
    for (yy in 0 until height) {
      for (xx in 0 until width) {
        if (xx < x || yy < y || xx >= x + bw || yy >= y + bh) outside += gray[yy * width + xx]
      }
    }
    if (outside.size >= 64 && std(outside) >= FLAT_STD) {
      bgRaw = laplacianOnMask(gray, width, height, x, y, bw, bh, invert = true)
    }
    val subjectUnit = unitSharp(subjectRaw)
    val bgUnit = unitSharp(bgRaw)
    val ratio = bgRaw / max(subjectRaw, 1e-6)
    var missed = subjectUnit < MISS_SUBJECT_MAX && ratio >= MISS_RATIO && bgRaw > 12.0
    val coverage = (bw * bh).toDouble() / max(1, width * height)
    if (coverage > 0.82) missed = false
    return mutableMapOf<String, Any?>(
      "subjectFound" to true,
      "subjectBox" to useBox,
      "subjectSharpRaw" to subjectRaw,
      "subjectSharp" to subjectUnit,
      "backgroundSharp" to bgUnit,
      "focusRatio" to ratio,
      "subjectCoverage" to coverage,
      "missedSubjectFocus" to missed,
      "wholeFrameSoft" to (subjectUnit < 0.12 && bgUnit < 0.12),
    )
  }

  private fun mainFace(faces: List<FaceBox>): FaceBox? {
    if (faces.isEmpty()) return null
    val flagged = faces.firstOrNull { it.isMain }
    if (flagged != null) return flagged
    return faces.maxByOrNull { it.area }
  }

  private fun subjectBox(gray: IntArray, width: Int, height: Int): IntArray? {
    if (width < 24 || height < 24) return null
    if (std(gray) < FLAT_STD) return null
    val edge = SALIENCY_EDGE
    val map = sharpnessMap(gray, width, height, edge)
    val center = centerPrior(edge)
    val combined = DoubleArray(edge * edge) { i ->
      0.45 * map[i] + 0.40 * map[i] + 0.15 * center[i]
    }
    normalizeInPlace(combined)
    val asU8 = combined.map { (it * 255.0).coerceIn(0.0, 255.0).toInt() }.toIntArray()
    val level = percentile(asU8, SUBJECT_TOP_PERCENTILE)
    var minX = edge
    var minY = edge
    var maxX = 0
    var maxY = 0
    var count = 0
    for (y in 0 until edge) {
      for (x in 0 until edge) {
        if (asU8[y * edge + x] >= level) {
          count++
          minX = min(minX, x)
          minY = min(minY, y)
          maxX = max(maxX, x)
          maxY = max(maxY, y)
        }
      }
    }
    if (count < edge * edge * 0.012) return null
    val scaleX = width.toDouble() / edge
    val scaleY = height.toDouble() / edge
    var x = (minX * scaleX).toInt()
    var y = (minY * scaleY).toInt()
    var w = ((maxX - minX + 1) * scaleX).toInt().coerceAtLeast(1)
    var h = ((maxY - minY + 1) * scaleY).toInt().coerceAtLeast(1)
    val padX = (w * 0.08).toInt()
    val padY = (h * 0.08).toInt()
    x = max(0, x - padX)
    y = max(0, y - padY)
    w = min(width - x, w + 2 * padX)
    h = min(height - y, h + 2 * padY)
    if (w < 8 || h < 8) return null
    return intArrayOf(x, y, w, h)
  }

  private fun sharpnessMap(gray: IntArray, width: Int, height: Int, edge: Int): DoubleArray {
    val lap = DoubleArray(width * height)
    for (y in 1 until height - 1) {
      for (x in 1 until width - 1) {
        val idx = y * width + x
        lap[idx] = kotlin.math.abs(
          (gray[idx - 1] + gray[idx + 1] + gray[idx - width] + gray[idx + width] - 4 * gray[idx]).toDouble()
        )
      }
    }
    val small = DoubleArray(edge * edge)
    val sx = width.toDouble() / edge
    val sy = height.toDouble() / edge
    for (y in 0 until edge) {
      for (x in 0 until edge) {
        var sum = 0.0
        var c = 0
        val x0 = (x * sx).toInt().coerceIn(0, width - 1)
        val y0 = (y * sy).toInt().coerceIn(0, height - 1)
        for (dy in -1..1) {
          for (dx in -1..1) {
            val xx = (x0 + dx).coerceIn(0, width - 1)
            val yy = (y0 + dy).coerceIn(0, height - 1)
            sum += lap[yy * width + xx]
            c++
          }
        }
        small[y * edge + x] = sum / c
      }
    }
    normalizeInPlace(small)
    return small
  }

  private fun centerPrior(edge: Int): DoubleArray {
    val out = DoubleArray(edge * edge)
    val axis = (0 until edge).map { -1.0 + 2.0 * it / (edge - 1) }
    for (y in 0 until edge) {
      for (x in 0 until edge) {
        val xs = axis[x]
        val ys = axis[y]
        out[y * edge + x] = kotlin.math.exp(-(xs * xs + ys * ys) / 1.4)
      }
    }
    return out
  }

  private fun regionSharpness(gray: IntArray, w: Int, h: Int, x: Int, y: Int, bw: Int, bh: Int): Double {
    if (bw < 2 || bh < 2) return 0.0
    val crop = IntArray(bw * bh)
    var flat = true
    for (yy in 0 until bh) {
      for (xx in 0 until bw) {
        val v = gray[(y + yy) * w + (x + xx)]
        crop[yy * bw + xx] = v
        if (v != crop[0]) flat = false
      }
    }
    if (flat || std(crop) < FLAT_STD) return 0.0
    var sum = 0.0
    var sumSq = 0.0
    val n = bw * bh.toDouble()
    for (yy in 1 until bh - 1) {
      for (xx in 1 until bw - 1) {
        val idx = yy * bw + xx
        val v = (crop[idx - 1] + crop[idx + 1] + crop[idx - bw] + crop[idx + bw] - 4 * crop[idx]).toDouble()
        sum += v
        sumSq += v * v
      }
    }
    val mean = sum / n
    return sumSq / n - mean * mean
  }

  private fun laplacianOnMask(gray: IntArray, w: Int, h: Int, bx: Int, by: Int, bw: Int, bh: Int, invert: Boolean): Double {
    val vals = mutableListOf<Double>()
    for (y in 1 until h - 1) {
      for (x in 1 until w - 1) {
        val inside = x >= bx && y >= by && x < bx + bw && y < by + bh
        if (inside == invert) continue
        val idx = y * w + x
        vals += (gray[idx - 1] + gray[idx + 1] + gray[idx - w] + gray[idx + w] - 4 * gray[idx]).toDouble()
      }
    }
    if (vals.isEmpty()) return 0.0
    val mean = vals.average()
    return vals.sumOf { (it - mean) * (it - mean) } / vals.size
  }

  fun toGray(rgb: Rgb): IntArray = IntArray(rgb.pixels.size) { i ->
    val p = rgb.pixels[i]
    (0.299 * ((p shr 16) and 0xff) + 0.587 * ((p shr 8) and 0xff) + 0.114 * (p and 0xff)).toInt()
  }

  fun regionSharpnessRgb(crop: Rgb): Double = ImageMath.laplacianVariance(crop)

  private fun std(values: Collection<Int>): Double {
    if (values.isEmpty()) return 0.0
    val mean = values.average()
    return sqrt(values.sumOf { (it - mean) * (it - mean) } / values.size)
  }

  private fun std(values: IntArray): Double = std(values.asList())

  private fun normalizeInPlace(values: DoubleArray) {
    val lo = values.minOrNull() ?: 0.0
    val hi = values.maxOrNull() ?: 0.0
    if (hi - lo < 1e-9) {
      values.fill(0.0)
      return
    }
    for (i in values.indices) values[i] = (values[i] - lo) / (hi - lo)
  }

  private fun percentile(sortedInput: IntArray, pct: Double): Int {
    val sorted = sortedInput.sorted()
    if (sorted.isEmpty()) return 0
    val i = ((sorted.size - 1) * pct / 100.0).toInt().coerceIn(0, sorted.size - 1)
    return sorted[i]
  }
}