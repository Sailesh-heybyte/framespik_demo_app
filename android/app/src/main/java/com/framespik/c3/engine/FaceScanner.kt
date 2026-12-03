package com.framespik.c3.engine

import ai.onnxruntime.OnnxTensor
import ai.onnxruntime.OrtEnvironment
import ai.onnxruntime.OrtSession
import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.graphics.Canvas
import android.graphics.Matrix
import android.graphics.Paint
import android.media.ExifInterface
import org.json.JSONArray
import org.json.JSONObject
import java.io.File
import java.io.FileOutputStream
import java.nio.FloatBuffer
import kotlin.math.max
import kotlin.math.min

/**
 * The desktop's album face scan (utility/embeddings/album_v3.py extract_internal_face_rows),
 * on the phone with ONNX Runtime:
 *   SCRFD det_10g at 640 (score 0.5, NMS 0.4) → for each face: norm_crop 112 → ArcFace 512
 *   + quality fields (face_quality.py) + 106 landmarks (2d106det, same crop as InsightFace).
 * The photo is read at 2048 px on its long side, like the desktop's FPK_ALBUM_FACE_EMBED_MAX_SIDE.
 */
class FaceScanner(private val models: ModelFiles) {
  private val env = OrtEnvironment.getEnvironment()
  // Loaded once, then shared: several scan threads run these sessions at once (OrtSession.run is
  // thread-safe). @Volatile so every thread sees them once load() has set them.
  @Volatile private var detector: OrtSession? = null
  @Volatile private var identity: OrtSession? = null
  @Volatile private var landmarks: OrtSession? = null
  @Volatile private var identityMeanStd = 127.5 to 127.5
  @Volatile private var landmarkMeanStd = 127.5 to 128.0

  class Face(
    val box: FloatArray, // x1 y1 x2 y2
    val score: Double,
    val kps: FloatArray, // 5 points, x y
  )

  class Timing(var decodeMs: Long = 0, var detectMs: Long = 0, var embedMs: Long = 0, var landmarkMs: Long = 0)

  @Synchronized
  fun load() {
    if (detector != null) return
    val options = OrtSession.SessionOptions().apply {
      setOptimizationLevel(OrtSession.SessionOptions.OptLevel.ALL_OPT)
      setIntraOpNumThreads(THREADS)
    }
    fun open(spec: ModelFiles.Spec): OrtSession =
      models.onnxPathOf(spec)?.let { env.createSession(it, options) } ?: env.createSession(models.bytesOf(spec), options)
    detector = open(ModelFiles.DETECT)
    identity = open(ModelFiles.IDENTITY)
    landmarks = open(ModelFiles.LANDMARKS)
    identityMeanStd = models.meanStdOf(ModelFiles.IDENTITY, 127.5)
    landmarkMeanStd = models.meanStdOf(ModelFiles.LANDMARKS, 128.0)
  }

  /**
   * Every face of one JPEG. Writes each aligned 112 px face as a JPEG into `cropDir`.
   * Returns { WH: [w, h], faces: [ {embedding, facePosition, landmarks5, landmarks106, detConf, …} ] }.
   */
  fun scan(jpeg: File, cropDir: File, cropPrefix: String, timing: Timing): JSONObject {
    load()
    var start = System.currentTimeMillis()
    val image = decodeUpright(jpeg)
    timing.decodeMs = System.currentTimeMillis() - start

    start = System.currentTimeMillis()
    val faces = detect(image)
    timing.detectMs = System.currentTimeMillis() - start

    val rows = JSONArray()
    faces.forEachIndexed { index, face ->
      var t = System.currentTimeMillis()
      val aligned = ImageMath.warp(image, ImageMath.similarity(face.kps, ARCFACE_DST), 112, 112)
      val embedding = embed(aligned)
      timing.embedMs += System.currentTimeMillis() - t

      t = System.currentTimeMillis()
      val points106 = landmarks106(image, face.box)
      timing.landmarkMs += System.currentTimeMillis() - t

      val cropFile = File(cropDir, "${cropPrefix}_$index.jpg")
      FileOutputStream(cropFile).use { aligned.toBitmap().compress(Bitmap.CompressFormat.JPEG, 88, it) }

      val fields = FaceQuality.strict(image, face.box, face.score, face.kps)
        ?: FaceQuality.minimal(image, face.box, face.score, face.kps)
      val (x1, y1, x2, y2) = face.box.map { it.toDouble() }
      fields.put("index", index)
      fields.put("embedding", JSONArray().apply { embedding.forEach { put(it.toDouble()) } })
      fields.put("facePosition", JSONArray("[[$x1,$y1],[$x2,$y1],[$x2,$y2],[$x1,$y2]]"))
      fields.put("landmarks5", JSONArray().apply { face.kps.forEach { put(it.toDouble()) } })
      fields.put("landmarks106", JSONArray().apply { points106.forEach { put(it.toDouble()) } })
      fields.put("cropPath", cropFile.absolutePath)
      rows.put(fields)
    }
    return JSONObject()
      .put("WH", JSONArray().put(image.width).put(image.height))
      .put("faces", rows)
  }

  // ---------- reading the photo ----------

  private fun decodeUpright(jpeg: File): Rgb {
    val bounds = BitmapFactory.Options().apply { inJustDecodeBounds = true }
    BitmapFactory.decodeFile(jpeg.absolutePath, bounds)
    val longSide = max(bounds.outWidth, bounds.outHeight)
    if (longSide <= 0) throw IllegalStateException("${jpeg.name} could not be read")
    var sample = 1
    while (longSide / (sample * 2) >= MAX_SIDE) sample *= 2
    var bitmap = BitmapFactory.decodeFile(
      jpeg.absolutePath,
      BitmapFactory.Options().apply {
        inSampleSize = sample
        inPreferredConfig = Bitmap.Config.ARGB_8888
      },
    ) ?: throw IllegalStateException("${jpeg.name} could not be read")
    val scale = MAX_SIDE.toFloat() / max(bitmap.width, bitmap.height)
    val rotation = when (ExifInterface(jpeg.absolutePath).getAttributeInt(ExifInterface.TAG_ORIENTATION, 1)) {
      ExifInterface.ORIENTATION_ROTATE_90 -> 90f
      ExifInterface.ORIENTATION_ROTATE_180 -> 180f
      ExifInterface.ORIENTATION_ROTATE_270 -> 270f
      else -> 0f
    }
    if (scale < 1f || rotation != 0f) {
      val matrix = Matrix().apply {
        if (scale < 1f) postScale(scale, scale)
        if (rotation != 0f) postRotate(rotation)
      }
      val next = Bitmap.createBitmap(bitmap, 0, 0, bitmap.width, bitmap.height, matrix, true)
      if (next !== bitmap) bitmap.recycle()
      bitmap = next
    }
    val rgb = Rgb.of(bitmap)
    bitmap.recycle()
    return rgb
  }

  // ---------- SCRFD ----------

  private fun detect(image: Rgb): List<Face> {
    // Letterbox into the top-left of a black 640×640 square (insightface SCRFD.detect).
    val imRatio = image.height.toDouble() / image.width
    val newW: Int
    val newH: Int
    if (imRatio > 1.0) {
      newH = DET_SIZE
      newW = (DET_SIZE / imRatio).toInt()
    } else {
      newW = DET_SIZE
      newH = (DET_SIZE * imRatio).toInt()
    }
    val detScale = newH.toDouble() / image.height
    val canvasBitmap = Bitmap.createBitmap(DET_SIZE, DET_SIZE, Bitmap.Config.ARGB_8888)
    val source = image.toBitmap()
    val scaled = Bitmap.createScaledBitmap(source, newW, newH, true)
    Canvas(canvasBitmap).apply {
      drawColor(android.graphics.Color.BLACK)
      drawBitmap(scaled, 0f, 0f, Paint(Paint.FILTER_BITMAP_FLAG))
    }
    val input = Rgb.of(canvasBitmap)
    source.recycle()
    scaled.recycle()
    canvasBitmap.recycle()

    val session = detector!!
    val tensor = OnnxTensor.createTensor(env, ImageMath.blob(input, 127.5, 128.0), longArrayOf(1, 3, DET_SIZE.toLong(), DET_SIZE.toLong()))
    val candidates = mutableListOf<Face>()
    tensor.use {
      session.run(mapOf(session.inputNames.first() to tensor)).use { result ->
        val outputs = (0 until result.size()).map { flat(result[it] as OnnxTensor) }
        STRIDES.forEachIndexed { idx, stride ->
          val scores = outputs[idx]
          val boxes = outputs[idx + 3]
          val points = outputs[idx + 6]
          val width = DET_SIZE / stride
          for (k in scores.indices) {
            val score = scores[k]
            if (score < SCORE_THRESHOLD) continue
            val cell = k / ANCHORS
            val cx = (cell % width) * stride.toFloat()
            val cy = (cell / width) * stride.toFloat()
            val box = floatArrayOf(
              ((cx - boxes[4 * k] * stride) / detScale).toFloat(),
              ((cy - boxes[4 * k + 1] * stride) / detScale).toFloat(),
              ((cx + boxes[4 * k + 2] * stride) / detScale).toFloat(),
              ((cy + boxes[4 * k + 3] * stride) / detScale).toFloat(),
            )
            val kps = FloatArray(10) { i ->
              val base = if (i % 2 == 0) cx else cy
              ((base + points[10 * k + i] * stride) / detScale).toFloat()
            }
            candidates += Face(box, score.toDouble(), kps)
          }
        }
      }
    }
    return nms(candidates.sortedByDescending { it.score })
  }

  private fun flat(tensor: OnnxTensor): FloatArray {
    val buffer: FloatBuffer = tensor.floatBuffer
    val out = FloatArray(buffer.remaining())
    buffer.get(out)
    return out
  }

  /** insightface SCRFD.nms: areas with +1, IoU over 0.4 dropped. */
  private fun nms(sorted: List<Face>): List<Face> {
    val keep = mutableListOf<Face>()
    val removed = BooleanArray(sorted.size)
    for (i in sorted.indices) {
      if (removed[i]) continue
      val a = sorted[i]
      keep += a
      val areaA = (a.box[2] - a.box[0] + 1) * (a.box[3] - a.box[1] + 1)
      for (j in i + 1 until sorted.size) {
        if (removed[j]) continue
        val b = sorted[j]
        val w = max(0f, min(a.box[2], b.box[2]) - max(a.box[0], b.box[0]) + 1)
        val h = max(0f, min(a.box[3], b.box[3]) - max(a.box[1], b.box[1]) + 1)
        val inter = w * h
        val areaB = (b.box[2] - b.box[0] + 1) * (b.box[3] - b.box[1] + 1)
        if (inter / (areaA + areaB - inter) > NMS_THRESHOLD) removed[j] = true
      }
    }
    return keep
  }

  // ---------- ArcFace ----------

  /** The raw 512-number embedding (not normalised), as the desktop uploads it. */
  private fun embed(aligned: Rgb): FloatArray {
    val session = identity!!
    val (mean, std) = identityMeanStd
    val tensor = OnnxTensor.createTensor(env, ImageMath.blob(aligned, mean, std), longArrayOf(1, 3, 112, 112))
    return tensor.use {
      session.run(mapOf(session.inputNames.first() to tensor)).use { result -> flat(result[0] as OnnxTensor) }
    }
  }

  // ---------- 106 landmarks ----------

  /** InsightFace Landmark.get: box centre, 1.5× the long side, 192 px; points back in photo pixels. */
  private fun landmarks106(image: Rgb, box: FloatArray): FloatArray {
    val session = landmarks!!
    val w = box[2] - box[0]
    val h = box[3] - box[1]
    val cx = (box[0] + box[2]) * 0.5
    val cy = (box[1] + box[3]) * 0.5
    val scale = LMK_SIZE / (max(w, h).coerceAtLeast(1f) * 1.5)
    val shiftX = LMK_SIZE * 0.5 - cx * scale
    val shiftY = LMK_SIZE * 0.5 - cy * scale
    val crop = ImageMath.warp(image, doubleArrayOf(scale, 0.0, shiftX, 0.0, scale, shiftY), LMK_SIZE, LMK_SIZE)
    val (mean, std) = landmarkMeanStd
    val tensor = OnnxTensor.createTensor(env, ImageMath.blob(crop, mean, std), longArrayOf(1, 3, LMK_SIZE.toLong(), LMK_SIZE.toLong()))
    val raw = tensor.use {
      session.run(mapOf(session.inputNames.first() to tensor)).use { result -> flat(result[0] as OnnxTensor) }
    }
    val offset = raw.size - LMK_POINTS * 2
    return FloatArray(LMK_POINTS * 2) { i ->
      val v = (raw[offset + i] + 1f) * (LMK_SIZE / 2)
      if (i % 2 == 0) ((v - shiftX) / scale).toFloat() else ((v - shiftY) / scale).toFloat()
    }
  }

  companion object {
    private val CORES = Runtime.getRuntime().availableProcessors()
    /** Photos scanned at the same time (4–5 cameras keep several arriving at once). */
    val SCAN_THREADS = (CORES / 3).coerceIn(2, 3)
    /** Cores each model run may use, so the parallel scans share the phone's cores without fighting. */
    private val THREADS = (CORES / SCAN_THREADS).coerceIn(1, 4)
    private const val MAX_SIDE = 2048
    private const val DET_SIZE = 640
    private const val ANCHORS = 2
    private val STRIDES = intArrayOf(8, 16, 32)
    private const val SCORE_THRESHOLD = 0.5f
    private const val NMS_THRESHOLD = 0.4f
    private const val LMK_SIZE = 192
    private const val LMK_POINTS = 106

    // insightface face_align.arcface_dst (112 × 112).
    private val ARCFACE_DST = floatArrayOf(
      38.2946f, 51.6963f, 73.5318f, 51.5014f, 56.0252f, 71.7366f, 41.5493f, 92.3655f, 70.7299f, 92.2041f,
    )
  }
}
