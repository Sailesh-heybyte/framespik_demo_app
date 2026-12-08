package com.framespik.c3.engine.culling

import com.framespik.c3.engine.ImageMath
import com.framespik.c3.engine.Rgb
import kotlin.math.abs
import kotlin.math.hypot
import kotlin.math.max
import kotlin.math.min

/**
 * Eye openness from 106-point eyelid outlines (desktop lids.py + eyes.py thresholds).
 */
object Lids {
  private val LID_POINTS = doubleArrayOf(0.05, 0.10, 0.14, 0.16, 0.19, 0.24, 0.27, 0.32)
  private val OPEN_POINTS = doubleArrayOf(0.05, 0.15, 0.28, 0.36, 0.50, 0.80, 0.88, 0.95)
  private const val UNREADABLE_OPEN = 0.62
  private const val IRIS_SEEN_OPEN = 0.62
  private const val EXCUSED_OPEN = 0.50
  private const val HEAD_BOWED = 0.32
  private const val LAUGH_MOUTH_OPEN = 0.38
  private const val LAUGH_MOUTH_WIDE = 0.92
  private const val MIN_FACE_PX = 48.0
  private const val MIN_EYE_PX = 9.0
  private const val SCLERA_MIN = 0.05
  private const val IRIS_CONTRAST_MIN = 0.20
  private const val GAZE_SCLERA_MIN = 0.08
  private const val VIEW_W = 64
  private const val VIEW_H = 40

  data class EyeReading(val width: Double, val lid: Double, val irisSeen: Boolean, val irisX: Double?, val sclera: Double, val contrast: Double)

  fun measureLids(
    rgb: Rgb,
    points106: FloatArray,
    kps5: FloatArray,
    faceW: Double,
    faceH: Double,
    glasses: Boolean,
    profile: Boolean,
  ): Map<String, Any> {
    val left = eyeReading(rgb, points106, leftEyeSpec())
    val right = eyeReading(rgb, points106, rightEyeSpec())
    val yaw = faceYaw(kps5)
    val lid = combinedLid(left, right, yaw)
    val lidOpen = interp(lid, LID_POINTS, OPEN_POINTS)
    val pitch = headPitch(points106)
    val (mouthOpen, mouthWide) = mouthShape(points106)
    val irisSeen = left.irisSeen || right.irisSeen
    val meanLuma = rgb.pixels.map { ((it shr 16) and 0xff) + ((it shr 8) and 0xff) + (it and 0xff) }.average() / 3.0
    val unreadable = glasses || profile || max(left.width, right.width) < MIN_EYE_PX ||
      min(faceW, faceH) < MIN_FACE_PX || meanLuma < 30.0

    val state: String
    val value: Double
    if (unreadable) {
      state = "unknown"
      value = if (lidOpen >= OPEN_ABS) lidOpen else UNREADABLE_OPEN
    } else if (irisSeen && lidOpen < IRIS_SEEN_OPEN) {
      state = "open"; value = IRIS_SEEN_OPEN
    } else if (lidOpen >= OPEN_ABS) {
      state = "open"; value = lidOpen
    } else if (pitch >= HEAD_BOWED) {
      state = "down"; value = EXCUSED_OPEN
    } else if (mouthOpen >= LAUGH_MOUTH_OPEN || mouthWide >= LAUGH_MOUTH_WIDE) {
      state = "laugh"; value = EXCUSED_OPEN
    } else if (lidOpen < BLINK_ABS) {
      state = "blink"; value = lidOpen
    } else {
      state = "half"; value = lidOpen
    }

    val signals = mapOf(
      "left" to interp(left.lid, LID_POINTS, OPEN_POINTS),
      "right" to interp(right.lid, LID_POINTS, OPEN_POINTS),
      "leftAperture" to left.lid,
      "rightAperture" to right.lid,
      "irisLeft" to left.irisSeen,
      "irisRight" to right.irisSeen,
      "leftIrisX" to left.irisX,
      "rightIrisX" to right.irisX,
      "pitch" to pitch,
      "mouthOpen" to mouthOpen,
      "mouthWide" to mouthWide,
      "state" to state,
    )
    return mapOf<String, Any>(
      "eyesOpen" to value,
      "closed" to (state == "blink"),
      "uncertain" to (state == "unknown"),
      "excused" to (state == "down" || state == "laugh"),
      "state" to state,
      "gaze" to (gaze(left, right, kps5, yaw) as Any),
      "lidOpen" to lidOpen,
      "pitch" to pitch,
      "mouthOpen" to mouthOpen,
      "signals" to signals,
    )
  }

  private fun leftEyeSpec() = intArrayOf(35, 41, 40, 42, 39, 36, 33, 37)
  private fun rightEyeSpec() = intArrayOf(89, 95, 94, 96, 93, 90, 87, 91)

  private fun eyeReading(rgb: Rgb, pts: FloatArray, spec: IntArray): EyeReading {
    val cornerA = spec[0]; val cornerB = spec[4]
    val upper = spec.slice(1..3)
    val lower = spec.slice(5..7)
    val ax = pts[cornerA * 2]; val ay = pts[cornerA * 2 + 1]
    val bx = pts[cornerB * 2]; val by = pts[cornerB * 2 + 1]
    val width = hypot((bx - ax).toDouble(), (by - ay).toDouble())
    var gapSum = 0.0
    for (i in 0 until 3) {
      val tx = pts[upper[i] * 2]; val ty = pts[upper[i] * 2 + 1]
      val bx2 = pts[lower[i] * 2]; val by2 = pts[lower[i] * 2 + 1]
      gapSum += hypot((tx - bx2).toDouble(), (ty - by2).toDouble())
    }
    val lid = if (width > 1e-6) gapSum / 3.0 / width else 0.0
    var reading = EyeReading(width, lid, false, null, 0.0, 0.0)
    if (width < MIN_EYE_PX) return reading
    val view = eyeView(rgb, pts, cornerA, upper, cornerB, lower, width) ?: return reading
    val evidence = irisEvidence(view)
    return reading.copy(
      irisSeen = evidence.irisSeen,
      irisX = evidence.irisX,
      sclera = evidence.sclera,
      contrast = evidence.contrast,
    )
  }

  private data class EyeView(val rgb: Rgb, val mask: BooleanArray, val leftX: Double, val rightX: Double)
  private data class IrisEvidence(val irisSeen: Boolean, val irisX: Double?, val sclera: Double, val contrast: Double)

  private fun eyeView(rgb: Rgb, pts: FloatArray, cornerA: Int, upper: List<Int>, cornerB: Int, lower: List<Int>, width: Double): EyeView? {
    val sx = pts[cornerA * 2].toDouble(); val sy = pts[cornerA * 2 + 1].toDouble()
    val ex = pts[cornerB * 2].toDouble(); val ey = pts[cornerB * 2 + 1].toDouble()
    val acrossX = (ex - sx) / width
    val acrossY = (ey - sy) / width
    val downX = -acrossY
    val downY = acrossX
    val scale = (VIEW_W * 0.8) / width
    val ox = sx - acrossX * (VIEW_W * 0.1 / scale) - downX * (VIEW_H * 0.5 / scale)
    val oy = sy - acrossY * (VIEW_W * 0.1 / scale) - downY * (VIEW_H * 0.5 / scale)
    val m = doubleArrayOf(acrossX * scale, -downX * scale, ox, acrossY * scale, downY * scale, oy)
    val view = ImageMath.warp(rgb, m, VIEW_W, VIEW_H)
    fun place(index: Int): Pair<Double, Double> {
      val px = pts[index * 2].toDouble(); val py = pts[index * 2 + 1].toDouble()
      val x = m[0] * px + m[1] * py + m[2]
      val y = m[3] * px + m[4] * py + m[5]
      return x to y
    }
    val leftX = place(cornerA).first
    val rightX = place(cornerB).first
    val mask = BooleanArray(VIEW_W * VIEW_H)
    var filled = 0
    for (col in 0 until VIEW_W) {
      if (col < leftX || col > rightX) continue
      val colD = col.toDouble()
      val topY = lidLineY(place(cornerA), upper.map { place(it) }, colD)
      val botY = lidLineY(place(cornerA), lower.map { place(it) }, colD)
      for (row in 0 until VIEW_H) {
        if (row >= min(topY, botY) - 0.5 && row <= max(topY, botY) + 0.5) {
          mask[row * VIEW_W + col] = true
          filled++
        }
      }
    }
    if (rightX - leftX < 8 || filled < 20) return null
    return EyeView(view, mask, leftX, rightX)
  }

  private fun lidLineY(start: Pair<Double, Double>, others: List<Pair<Double, Double>>, col: Double): Double {
    val xs = (listOf(start) + others).sortedBy { it.first }
    if (xs.size < 2) return start.second
    for (i in 0 until xs.size - 1) {
      val a = xs[i]; val b = xs[i + 1]
      if (col >= a.first && col <= b.first && b.first > a.first) {
        val t = (col - a.first) / (b.first - a.first)
        return a.second + t * (b.second - a.second)
      }
    }
    return xs.last().second
  }

  private fun irisEvidence(view: EyeView): IrisEvidence {
    val span = view.rightX - view.leftX
    val irisW = max(3, (0.38 * span).toInt())
    val cols = IntArray(view.rgb.width)
    cols.indices.forEach { c -> cols[c] = c }
    val luma = DoubleArray(view.rgb.width)
    val counts = IntArray(view.rgb.width)
    for (x in 0 until view.rgb.width) {
      var sum = 0.0
      var n = 0
      for (y in 0 until view.rgb.height) {
        if (!view.mask[y * view.rgb.width + x]) continue
        val p = view.rgb.pixels[y * view.rgb.width + x]
        sum += (0.299 * ((p shr 16) and 0xff) + 0.587 * ((p shr 8) and 0xff) + 0.114 * (p and 0xff))
        n++
      }
      counts[x] = n
      if (n > 0) luma[x] = sum / n
    }
    val filled = counts.indices.filter { counts[it] > 0 }
    if (filled.size <= irisW + 2) return IrisEvidence(false, null, 0.0, 0.0)
    var bestStart = 0
    var bestAvg = Double.MAX_VALUE
    for (start in 0..filled.size - irisW) {
      val from = filled[start]
      var avg = 0.0
      for (k in 0 until irisW) avg += luma[from + k]
      avg /= irisW
      if (avg < bestAvg) {
        bestAvg = avg
        bestStart = from
      }
    }
    val flank = filled.filter { it < bestStart || it >= bestStart + irisW }.map { luma[it] }
    val contrast = if (flank.isEmpty()) 0.0 else {
      val sorted = flank.sorted()
      (sorted[(sorted.size * 0.75).toInt().coerceIn(0, sorted.size - 1)] - bestAvg) / 255.0
    }
    val irisX = (bestStart + (irisW - 1) * 0.5 - view.leftX) / span
    var white = 0
    var maskCount = 0
    var skinV = 128.0
    val vals = mutableListOf<Double>()
    view.mask.forEachIndexed { i, on ->
      if (!on) {
        val p = view.rgb.pixels[i]
        vals += max((p shr 16) and 0xff, max((p shr 8) and 0xff, p and 0xff)).toDouble()
      } else maskCount++
    }
    if (vals.isNotEmpty()) {
      vals.sort()
      skinV = vals[vals.size / 2]
    }
    for (y in 0 until view.rgb.height) {
      for (x in 0 until view.rgb.width) {
        val i = y * view.rgb.width + x
        if (!view.mask[i]) continue
        val p = view.rgb.pixels[i]
        val v = max((p shr 16) and 0xff, max((p shr 8) and 0xff, p and 0xff))
        val s = max(v - min((p shr 16) and 0xff, min((p shr 8) and 0xff, p and 0xff)), 0)
        if (v > max(skinV * 1.02, 100.0) && s < 90) white++
      }
    }
    val sclera = if (maskCount > 0) white.toDouble() / maskCount else 0.0
    val seen = sclera >= SCLERA_MIN && contrast >= IRIS_CONTRAST_MIN && irisX in 0.25..0.75
    return IrisEvidence(seen, if (seen) irisX else null, sclera, contrast)
  }

  private fun combinedLid(left: EyeReading, right: EyeReading, yaw: Double): Double {
    if (yaw >= 0.16) {
      val (near, far) = if (left.width >= right.width) left to right else right to left
      return 0.75 * near.lid + 0.25 * far.lid
    }
    val low = min(left.lid, right.lid)
    val high = max(left.lid, right.lid)
    return 0.70 * low + 0.30 * (low + high) * 0.5
  }

  private fun headPitch(pts: FloatArray): Double {
    val (middle, down, _) = eyeFrame(pts)
    val chinX = pts[0].toDouble(); val chinY = pts[1].toDouble()
    val faceH = (chinX - middle.first) * down.first + (chinY - middle.second) * down.second
    if (faceH < 1e-6) return 0.0
    val noseX = pts[86 * 2].toDouble(); val noseY = pts[86 * 2 + 1].toDouble()
    return ((noseX - middle.first) * down.first + (noseY - middle.second) * down.second) / faceH
  }

  private fun mouthShape(pts: FloatArray): Pair<Double, Double> {
    val (_, down, span) = eyeFrame(pts)
    var minP = Double.MAX_VALUE
    var maxP = -Double.MAX_VALUE
    for (i in 52 until 72) {
      val x = pts[i * 2].toDouble(); val y = pts[i * 2 + 1].toDouble()
      val p = x * down.first + y * down.second
      minP = min(minP, p)
      maxP = max(maxP, p)
    }
    val wide = hypot(pts[61 * 2] - pts[52 * 2].toDouble(), pts[61 * 2 + 1] - pts[52 * 2 + 1].toDouble())
    return (maxP - minP) / span to wide / span
  }

  private fun eyeFrame(pts: FloatArray): Triple<Pair<Double, Double>, Pair<Double, Double>, Double> {
    fun mean(indices: IntArray): Pair<Double, Double> {
      var sx = 0.0; var sy = 0.0
      indices.forEach { i -> sx += pts[i * 2]; sy += pts[i * 2 + 1] }
      return sx / indices.size to sy / indices.size
    }
    val left = mean(intArrayOf(35, 39, 41, 40, 42, 36, 33, 37))
    val right = mean(intArrayOf(89, 93, 95, 94, 96, 90, 87, 91))
    val acrossX = right.first - left.first
    val acrossY = right.second - left.second
    val sp = hypot(acrossX, acrossY)
    val middle = (left.first + right.first) * 0.5 to (left.second + right.second) * 0.5
    if (sp < 1e-6) return Triple(middle, 0.0 to 1.0, 1.0)
    val down = (-acrossY / sp) to (acrossX / sp)
    return Triple(middle, down, sp)
  }

  private fun gaze(left: EyeReading, right: EyeReading, kps: FloatArray, yaw: Double): Double? {
    val readings = listOf(left, right).map {
      if (it.sclera >= GAZE_SCLERA_MIN && it.contrast >= IRIS_CONTRAST_MIN) it.irisX else null
    }
    if (yaw < 0.16 && readings.any { it == null }) return null
    if (readings.all { it == null }) return null
    return irisGaze(
      mapOf("irisX" to readings[0]),
      mapOf("irisX" to readings[1]),
      kps,
    )
  }

  private fun irisGaze(left: Map<String, Double?>, right: Map<String, Double?>, kps: FloatArray): Double? {
    val measured = mutableListOf<Pair<String, Double>>()
    left["irisX"]?.let { measured += "L" to it }
    right["irisX"]?.let { measured += "R" to it }
    if (measured.isEmpty()) return null
    var yaw = 0.0
    if (kps.size >= 6) {
      val span = hypot((kps[2] - kps[0]).toDouble(), (kps[3] - kps[1]).toDouble())
      if (span > 1e-6) yaw = (kps[4] - (kps[0] + kps[2]) * 0.5f).toDouble() / span
    }
    if (abs(yaw) >= 0.16) {
      val near = if (yaw > 0) "L" else "R"
      val nearX = measured.firstOrNull { it.first == near }?.second ?: measured[0].second
      val towardNose = if (yaw > 0) nearX - 0.50 else 0.50 - nearX
      return if (towardNose >= 0.12) (0.74 + 0.26 * min(1.0, towardNose / 0.30)).coerceIn(0.0, 1.0)
      else (0.35 - towardNose).coerceIn(0.08, 0.40)
    }
    val xs = measured.map { it.second }
    val offsets = xs.map { abs(it - 0.50) }
    val signed = xs.map { it - 0.50 }
    val worst = if (xs.size == 2 && signed[0] * signed[1] <= 0 || offsets.minOrNull()!! < 0.08) offsets.minOrNull()!!
    else max(offsets.maxOrNull()!!, if (xs.size == 2 && signed[0] * signed[1] > 0 && offsets.maxOrNull()!! >= 0.16) offsets.maxOrNull()!! * 1.15 else offsets.maxOrNull()!!)
    return if (worst < 0.12) (0.78 + (0.12 - worst) * 1.5).coerceIn(0.0, 1.0)
    else (1.0 - worst / 0.20).coerceIn(0.0, 1.0)
  }

  private fun interp(x: Double, xs: DoubleArray, ys: DoubleArray): Double {
    if (x <= xs.first()) return ys.first()
    if (x >= xs.last()) return ys.last()
    for (i in 0 until xs.size - 1) {
      if (x >= xs[i] && x <= xs[i + 1]) {
        val t = (x - xs[i]) / (xs[i + 1] - xs[i])
        return ys[i] + t * (ys[i + 1] - ys[i])
      }
    }
    return ys.last()
  }
}