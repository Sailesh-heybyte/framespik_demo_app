package com.framespik.c3.engine.culling

import com.framespik.c3.engine.Rgb
import kotlin.math.abs
import kotlin.math.max
import kotlin.math.min

/** Technical gates from desktop checks.py (flags only). */
object Checks {
  fun technicalFlags(
    rgb: Rgb?,
    lumaMean: Double,
    lumaStd: Double,
    laplacian: Double,
    iso: Double?,
    subjectSharp: Double?,
  ): Map<String, Any> {
    val flags = mutableListOf<String>()
    if (rgb == null || rgb.pixels.isEmpty()) {
      return mapOf("flags" to listOf("decodeFail"), "highlightFrac" to 0.0, "noise" to 0.0, "redEye" to 0.0, "yellowRitual" to 0.0)
    }
    var highlight = 0
    var shadow = 0
    var yellow = 0
    val n = rgb.pixels.size
    rgb.pixels.forEach { p ->
      val r = (p shr 16) and 0xff
      val gch = (p shr 8) and 0xff
      val b = p and 0xff
      val g = (0.299 * r + 0.587 * gch + 0.114 * b).toInt()
      if (g > 248) highlight++
      if (g < 12) shadow++
      if (r > 120 && gch > 90 && b < 80 && r > b * 1.2) yellow++
    }
    val highlightFrac = highlight.toDouble() / n
    val shadowFrac = shadow.toDouble() / n
    val yellowFrac = yellow.toDouble() / n

    var noise = 0.0
    if (rgb.width > 16 && rgb.height > 16) {
      val small = rgb.crop(0, 0, rgb.width - rgb.width % 2, rgb.height - rgb.height % 2)
      if (small != null) noise = subSampleLaplacian(small)
    }
    if (lumaMean < 26 && lumaStd < 28) flags += "tooDark"
    if (lumaMean > 230 || highlightFrac > 0.22) flags += "tooBright"
    if (laplacian < 8 && lumaStd > 10) {
      if (subjectSharp == null || subjectSharp < 0.28) flags += "missedFocus"
    }
    if (motionBlur(rgb, laplacian)) flags += "motionBlur"
    if (iso != null && iso >= 2500 && noise > 80) flags += "noisy"

    return mapOf(
      "flags" to flags,
      "highlightFrac" to highlightFrac,
      "shadowFrac" to shadowFrac,
      "noise" to noise,
      "yellowRitual" to yellowFrac,
      "redEye" to 0.0,
    )
  }

  fun redEyeScore(rgb: Rgb, cx: Double, cy: Double, radius: Int): Double {
    val x1 = max(0, (cx - radius).toInt())
    val y1 = max(0, (cy - radius).toInt())
    val x2 = min(rgb.width, (cx + radius).toInt())
    val y2 = min(rgb.height, (cy + radius).toInt())
    val patch = rgb.crop(x1, y1, x2, y2) ?: return 0.0
    var pupil = 0
    var pupilExcess = 0.0
    val excess = DoubleArray(patch.pixels.size)
    patch.pixels.forEachIndexed { i, p ->
      val r = (p shr 16) and 0xff
      val g = (p shr 8) and 0xff
      val b = p and 0xff
      val ex = r - max(g, b).toDouble()
      excess[i] = ex
      if (r > 150 && r > g * 1.65 && r > b * 1.65 && g < 90 && b < 90) {
        pupil++
        pupilExcess += ex
      }
    }
    if (pupil < 4) return 0.0
    pupilExcess /= pupil
    val surround = excess.filter { it < 80 }
    val surroundExcess = if (surround.isEmpty()) 0.0 else {
      val sorted = surround.sorted()
      sorted[sorted.size / 2]
    }
    if (pupilExcess < surroundExcess + 45.0) return 0.0
    return pupil.toDouble() / patch.pixels.size
  }

  private fun motionBlur(rgb: Rgb, laplacian: Double): Boolean {
    if (laplacian >= 18 || rgb.pixels.size < 400) return false
    val gray = gray(rgb)
    var gxSum = 0.0
    var gySum = 0.0
    val w = rgb.width
    val h = rgb.height
    for (y in 1 until h - 1) {
      for (x in 1 until w - 1) {
        val idx = y * w + x
        gxSum += abs(gray[idx + 1] - gray[idx - 1])
        gySum += abs(gray[idx + w] - gray[idx - w])
      }
    }
    val count = ((w - 2) * (h - 2)).toDouble()
    val gx = gxSum / count
    val gy = gySum / count
    val aniso = max(gx, gy) / (min(gx, gy) + 1e-6)
    return aniso >= 2.4
  }

  private fun subSampleLaplacian(rgb: Rgb): Double {
    val step = 2
    val w = rgb.width / step
    val h = rgb.height / step
    if (w < 2 || h < 2) return 0.0
    val gray = IntArray(w * h)
    for (y in 0 until h) {
      for (x in 0 until w) {
        val p = rgb.pixels[(y * step) * rgb.width + (x * step)]
        gray[y * w + x] = (0.299 * ((p shr 16) and 0xff) + 0.587 * ((p shr 8) and 0xff) + 0.114 * (p and 0xff)).toInt()
      }
    }
    return laplacianVar(gray, w, h)
  }

  private fun gray(rgb: Rgb): IntArray = IntArray(rgb.pixels.size) { i ->
    val p = rgb.pixels[i]
    (0.299 * ((p shr 16) and 0xff) + 0.587 * ((p shr 8) and 0xff) + 0.114 * (p and 0xff)).toInt()
  }

  private fun laplacianVar(gray: IntArray, w: Int, h: Int): Double {
    var sum = 0.0
    var sumSq = 0.0
    val n = w * h.toDouble()
    for (y in 1 until h - 1) {
      for (x in 1 until w - 1) {
        val v = (gray[y * w + x - 1] + gray[y * w + x + 1] + gray[(y - 1) * w + x] + gray[(y + 1) * w + x] -
          4 * gray[y * w + x]).toDouble()
        sum += v
        sumSq += v * v
      }
    }
    val mean = sum / n
    return sumSq / n - mean * mean
  }
}