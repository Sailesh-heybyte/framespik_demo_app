package com.framespik.c3.engine

import android.graphics.Bitmap
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.nio.FloatBuffer
import kotlin.math.floor
import kotlin.math.roundToInt

/** An RGB picture as packed ARGB ints (what Bitmap.getPixels gives). */
class Rgb(val width: Int, val height: Int, val pixels: IntArray) {
  fun r(x: Int, y: Int) = (pixels[y * width + x] shr 16) and 0xff
  fun g(x: Int, y: Int) = (pixels[y * width + x] shr 8) and 0xff
  fun b(x: Int, y: Int) = pixels[y * width + x] and 0xff

  fun toBitmap(): Bitmap = Bitmap.createBitmap(pixels, width, height, Bitmap.Config.ARGB_8888)

  /** The pixels inside [x1, x2) × [y1, y2), clamped to the picture. */
  fun crop(x1: Int, y1: Int, x2: Int, y2: Int): Rgb? {
    val left = x1.coerceIn(0, width)
    val top = y1.coerceIn(0, height)
    val right = x2.coerceIn(0, width)
    val bottom = y2.coerceIn(0, height)
    if (right <= left || bottom <= top) return null
    val w = right - left
    val h = bottom - top
    val out = IntArray(w * h)
    for (y in 0 until h) System.arraycopy(pixels, (top + y) * width + left, out, y * w, w)
    return Rgb(w, h, out)
  }

  companion object {
    fun of(bitmap: Bitmap): Rgb {
      val pixels = IntArray(bitmap.width * bitmap.height)
      bitmap.getPixels(pixels, 0, bitmap.width, 0, 0, bitmap.width, bitmap.height)
      return Rgb(bitmap.width, bitmap.height, pixels)
    }
  }
}

/** Image helpers that match the OpenCV / InsightFace steps the desktop uses. */
object ImageMath {

  /** cv2.dnn.blobFromImage(img, 1/std, size, (mean,mean,mean), swapRB=True): NCHW, R G B. */
  fun blob(image: Rgb, mean: Double, std: Double): FloatBuffer {
    val plane = image.width * image.height
    val buffer = ByteBuffer.allocateDirect(plane * 3 * 4).order(ByteOrder.nativeOrder()).asFloatBuffer()
    val m = mean.toFloat()
    val inv = (1.0 / std).toFloat()
    for (i in 0 until plane) {
      val p = image.pixels[i]
      buffer.put(i, (((p shr 16) and 0xff) - m) * inv)
      buffer.put(plane + i, (((p shr 8) and 0xff) - m) * inv)
      buffer.put(2 * plane + i, ((p and 0xff) - m) * inv)
    }
    buffer.rewind()
    return buffer
  }

  /**
   * Similarity transform (scale + rotation + shift) taking `src` points onto `dst` with the least
   * squared error: the same answer as skimage SimilarityTransform.estimate (Umeyama) for faces.
   * Returns the 2×3 matrix [a, -b, tx, b, a, ty].
   */
  fun similarity(src: FloatArray, dst: FloatArray): DoubleArray {
    val n = src.size / 2
    var sx = 0.0; var sy = 0.0; var dx = 0.0; var dy = 0.0
    for (i in 0 until n) {
      sx += src[2 * i]; sy += src[2 * i + 1]; dx += dst[2 * i]; dy += dst[2 * i + 1]
    }
    sx /= n; sy /= n; dx /= n; dy /= n
    var norm = 0.0; var dot = 0.0; var cross = 0.0
    for (i in 0 until n) {
      val ax = src[2 * i] - sx
      val ay = src[2 * i + 1] - sy
      val bx = dst[2 * i] - dx
      val by = dst[2 * i + 1] - dy
      norm += ax * ax + ay * ay
      dot += ax * bx + ay * by
      cross += ax * by - ay * bx
    }
    val a = dot / norm
    val b = cross / norm
    return doubleArrayOf(a, -b, dx - (a * sx - b * sy), b, a, dy - (b * sx + a * sy))
  }

  /** cv2.warpAffine(img, M, (w, h), borderValue=0), bilinear. M maps source → destination. */
  fun warp(src: Rgb, m: DoubleArray, width: Int, height: Int): Rgb {
    val det = m[0] * m[4] - m[1] * m[3]
    val i0 = m[4] / det
    val i1 = -m[1] / det
    val i3 = -m[3] / det
    val i4 = m[0] / det
    val i2 = -(i0 * m[2] + i1 * m[5])
    val i5 = -(i3 * m[2] + i4 * m[5])
    val out = IntArray(width * height)
    for (y in 0 until height) {
      for (x in 0 until width) {
        val fx = i0 * x + i1 * y + i2
        val fy = i3 * x + i4 * y + i5
        out[y * width + x] = sample(src, fx, fy)
      }
    }
    return Rgb(width, height, out)
  }

  private fun sample(src: Rgb, fx: Double, fy: Double): Int {
    val x0 = floor(fx).toInt()
    val y0 = floor(fy).toInt()
    val ax = fx - x0
    val ay = fy - y0
    var r = 0.0; var g = 0.0; var b = 0.0
    for (j in 0..1) {
      for (i in 0..1) {
        val x = x0 + i
        val y = y0 + j
        if (x < 0 || y < 0 || x >= src.width || y >= src.height) continue
        val w = (if (i == 0) 1 - ax else ax) * (if (j == 0) 1 - ay else ay)
        val p = src.pixels[y * src.width + x]
        r += w * ((p shr 16) and 0xff)
        g += w * ((p shr 8) and 0xff)
        b += w * (p and 0xff)
      }
    }
    return (0xff shl 24) or (r.roundToInt().coerceIn(0, 255) shl 16) or
      (g.roundToInt().coerceIn(0, 255) shl 8) or b.roundToInt().coerceIn(0, 255)
  }

  /** cv2.cvtColor(BGR2GRAY) then cv2.Laplacian(CV_64F).var(): sharpness of a region. */
  fun laplacianVariance(image: Rgb): Double {
    val w = image.width
    val h = image.height
    if (w < 2 || h < 2) return 0.0
    val gray = IntArray(w * h)
    for (i in gray.indices) {
      val p = image.pixels[i]
      gray[i] = (0.299 * ((p shr 16) and 0xff) + 0.587 * ((p shr 8) and 0xff) + 0.114 * (p and 0xff)).roundToInt()
    }
    // OpenCV's default border mirrors without repeating the edge (BORDER_REFLECT_101).
    fun at(x: Int, y: Int): Int {
      val cx = if (x < 0) -x else if (x >= w) 2 * w - x - 2 else x
      val cy = if (y < 0) -y else if (y >= h) 2 * h - y - 2 else y
      return gray[cy * w + cx]
    }
    var sum = 0.0
    var sumSq = 0.0
    for (y in 0 until h) {
      for (x in 0 until w) {
        val v = (at(x - 1, y) + at(x + 1, y) + at(x, y - 1) + at(x, y + 1) - 4 * at(x, y)).toDouble()
        sum += v
        sumSq += v * v
      }
    }
    val count = (w * h).toDouble()
    val mean = sum / count
    return sumSq / count - mean * mean
  }

  /** Share of pixels inside OpenCV's YCrCb skin range (Cr 133..173, Cb 77..127). */
  fun skinFraction(image: Rgb?): Double {
    if (image == null || image.pixels.isEmpty()) return 0.0
    var count = 0
    image.pixels.forEach { p ->
      val r = (p shr 16) and 0xff
      val g = (p shr 8) and 0xff
      val b = p and 0xff
      val y = 0.299 * r + 0.587 * g + 0.114 * b
      val cr = ((r - y) * 0.713 + 128).roundToInt()
      val cb = ((b - y) * 0.564 + 128).roundToInt()
      if (cr in 133..173 && cb in 77..127) count += 1
    }
    return count.toDouble() / image.pixels.size
  }
}
