package com.framespik.c3.engine.culling

import android.graphics.BitmapFactory
import com.framespik.c3.engine.FaceQuality
import com.framespik.c3.engine.ImageMath
import com.framespik.c3.engine.Rgb
import org.json.JSONArray
import org.json.JSONObject
import java.io.File
import kotlin.math.abs
import kotlin.math.exp
import kotlin.math.hypot
import kotlin.math.max
import kotlin.math.min
import kotlin.math.pow

/** Merges analysis imaging JSON and faces JSON into one [FrameRecord]. */
object PhotoAnalyze {
  private const val MIN_FACE_PX = 36.0
  private const val MIN_FACE_AREA_FRAC = 0.002
  private const val MAX_FACE_AREA_FRAC = 0.45
  private const val CENTER_SIGMA = 0.22
  private const val OPEN_FLOOR = 0.38

  data class MeasuredFace(
    val cx: Double,
    val cy: Double,
    val nx1: Double,
    val ny1: Double,
    val nx2: Double,
    val ny2: Double,
    val area: Double,
    val minDim: Double,
    var weight: Double = 1.0,
    var subjectness: Double = 0.0,
    var eyesOpen: Double = 0.7,
    var eyeClosed: Boolean = false,
    var eyeUncertain: Boolean = false,
    var eyesExcused: Boolean = false,
    var lidOpen: Double? = null,
    var looking: Double = 0.7,
    var mouthClosed: Double = 0.7,
    var sharpRaw: Double = 0.0,
    var sharp: Double = 0.0,
    var glasses: Boolean = false,
    var profile: Boolean = false,
    var clipped: Boolean = false,
    var embedding: DoubleArray = DoubleArray(0),
  )

  fun analyzePhoto(
    photo: JSONObject,
    imagingFile: File?,
    facesFile: File?,
    jpegFile: File?,
  ): FrameRecord {
    val imaging = if (imagingFile?.isFile == true) JSONObject(imagingFile.readText()) else JSONObject()
    val facesRoot = if (facesFile?.isFile == true) JSONObject(facesFile.readText()) else JSONObject().put("faces", JSONArray())
    val path = photo.optString("jpegPath").ifEmpty { imaging.optString("path") }
    val frame = FrameRecord(
      path = path,
      imageId = imageId(path),
      fileName = File(path).name,
      fileNameIndex = fileNameIndex(File(path).name),
      camera = photo.optString("camera").ifEmpty { imaging.optJSONObject("exif")?.optString("camera") },
    )
    if (path.isNotEmpty()) {
      frame.mtime = File(path).lastModified().toDouble() / 1000.0
    }
    val exif = imaging.optJSONObject("exif")
    if (exif != null) {
      frame.capturedAt = exif.optString("capturedAt").ifEmpty { null }
      frame.exposureBias = exifDouble(exif, "exposureBias")
      frame.exposureTime = exifDouble(exif, "exposureTime")
      frame.fNumber = exifDouble(exif, "fNumber")
      frame.iso = exifDouble(exif, "iso")
      frame.focalLength = exifDouble(exif, "focalLength")
      if (exif.has("exifWidth") && !exif.isNull("exifWidth")) frame.width = exif.getInt("exifWidth")
      if (exif.has("exifHeight") && !exif.isNull("exifHeight")) frame.height = exif.getInt("exifHeight")
    }
    frame.contentKey = imaging.optString("contentKey")
    frame.laplacian = HexFloat.opt(imaging, "laplacian")
    frame.lumaMean = HexFloat.opt(imaging, "lumaMean")
    frame.lumaStd = HexFloat.opt(imaging, "lumaStd")
    frame.ahash = HexFloat.parseHash64(imaging.optString("ahash"))
    frame.dhash = HexFloat.parseHash64(imaging.optString("dhash"))
    frame.colorSig = HexFloat.signature(imaging)
    val (tw, th) = HexFloat.thumbSize(imaging)
    if (tw > 0 && frame.width == 0) frame.width = tw
    if (th > 0 && frame.height == 0) frame.height = th
    if (photo.has("width")) frame.width = photo.getInt("width")
    if (photo.has("height")) frame.height = photo.getInt("height")

    val rgb = loadRgb(jpegFile, photo.optString("thumbPath"))
    if (rgb == null) {
      frame.decodeFailed = true
      return frame
    }
    frame.width = rgb.width
    frame.height = rgb.height

    return try {
      fillSubjects(frame, rgb, facesRoot)
      frame
    } catch (_: Throwable) {
      frame.analysisFailed = true
      frame
    }
  }

  private fun fillSubjects(frame: FrameRecord, rgb: Rgb, facesRoot: JSONObject) {
    val facesJson = facesRoot.optJSONArray("faces") ?: JSONArray()
    val w = rgb.width.toDouble()
    val h = rgb.height.toDouble()
    val sized = mutableListOf<MeasuredFace>()
    for (i in 0 until facesJson.length()) {
      val row = facesJson.getJSONObject(i)
      val face = measureFace(rgb, row, w, h) ?: continue
      val share = (face.nx2 - face.nx1) * (face.ny2 - face.ny1)
      if (face.minDim < MIN_FACE_PX || share < MIN_FACE_AREA_FRAC || share > MAX_FACE_AREA_FRAC) continue
      sized += face
    }
    if (sized.isEmpty()) {
      frame.faceCount = 0
      frame.flags.clear()
      val tech = Checks.technicalFlags(rgb, frame.lumaMean, frame.lumaStd, frame.laplacian, frame.iso, null)
      frame.flags += (tech["flags"] as List<String>)
      return
    }
    val medianArea = sized.map { it.area }.sorted().let { it[it.size / 2] }
    for (face in sized) {
      val centerW = exp(-((face.cx - 0.5).pow2() + (face.cy - 0.58).pow2()) / (2 * CENTER_SIGMA * CENTER_SIGMA))
      val sizeW = (face.area / max(medianArea, 1.0)).coerceIn(0.45, 2.2)
      face.weight = sizeW.pow(1.35) * (0.55 + 0.45 * centerW)
      face.clipped = face.nx1 < 0.01 || face.ny1 < 0.01 || face.nx2 > 0.99 || face.ny2 > 0.99
      face.subjectness = subjectness(face, medianArea)
    }
    sized.sortByDescending { it.subjectness }
    val main = pickMain(sized)
    val primaries = (listOf(main) + sized.filter { it !== main && it.area >= 0.35 * medianArea }).take(5)
    val standing = sized.filter {
      it !== main && it.cy < 0.42 && it.area >= 0.35 * medianArea && it.cx in 0.08..0.92 &&
        !it.clipped && it.looking >= 0.18
    }
    fun weighted(key: (MeasuredFace) -> Double, rows: List<MeasuredFace>): Double {
      if (rows.isEmpty()) return 0.7
      if (main in rows && rows.size > 1) {
        val others = rows.filter { it !== main }
        return 0.62 * key(main) + 0.38 * others.map(key).average()
      }
      return key(main)
    }
    frame.faceCount = sized.size
    frame.primaryFaceCount = primaries.size
    frame.eyesOpenWeighted = weighted({ it.eyesOpen }, primaries)
    frame.lookingStraight = main.looking
    frame.mouthClosed = main.mouthClosed
    frame.subjectSharpRaw = weighted({ it.sharpRaw }, primaries)
    frame.subjectSharp = weighted({ it.sharp }, primaries)
    frame.groupEyesOpenRate = sized.count { it.eyesOpen >= OPEN_FLOOR }.toDouble() / sized.size
    frame.closedPrimaryCount = primaries.count { !it.eyeUncertain && (it.eyeClosed || it.eyesOpen < BLINK_ABS + 0.08) }
    frame.standingClosedCount = standing.count { !it.eyeUncertain && (it.eyeClosed || it.eyesOpen < BLINK_ABS + 0.08) }
    frame.standingEyesMin = standing.minOfOrNull { it.eyesOpen } ?: 1.0
    frame.mainEyesOpen = main.eyesOpen
    frame.mainLooking = main.looking
    frame.eyeUncertain = main.eyeUncertain
    frame.coolingGlasses = main.glasses
    frame.colorRich = colorRich(rgb)
    frame.composeScore = 0.55 + 0.15 * min(1.0, frame.groupEyesOpenRate)
    frame.salientSharp = frame.subjectSharp
    frame.faceMaps = sized.map { faceMap(it) }.toMutableList()

    val focusFaces = primaries.map {
      SubjectFocus.FaceBox(it.nx1, it.ny1, it.nx2, it.ny2, it.area, it === main)
    }
    val focus = SubjectFocus.analyzeFocus(rgb, focusFaces, frame.laplacian)
    frame.salientSharp = HexFloat.d(focus["subjectSharp"])
    frame.salientBackgroundSharp = HexFloat.d(focus["backgroundSharp"])
    frame.salientFocusRatio = HexFloat.d(focus["focusRatio"])
    frame.salientCoverage = HexFloat.d(focus["subjectCoverage"])
    frame.salientFound = focus["subjectFound"] == true
    frame.missedSubjectFocus = focus["missedSubjectFocus"] == true
    frame.wholeFrameSoft = focus["wholeFrameSoft"] == true
    frame.focusRegion = focus["focusRegion"] as? String ?: ""

    val tech = Checks.technicalFlags(rgb, frame.lumaMean, frame.lumaStd, frame.laplacian, frame.iso, frame.subjectSharp)
    frame.flags = ((subjectFlags(main, primaries, frame) + (tech["flags"] as List<String>))).distinct().toMutableList()
    if (frame.missedSubjectFocus) frame.flags += "missedFocus"
    if (main.glasses) frame.flags += "coolingGlasses"
  }

  private fun measureFace(rgb: Rgb, row: JSONObject, w: Double, h: Double): MeasuredFace? {
    val pos = row.optJSONArray("facePosition") ?: return null
    if (pos.length() < 4) return null
    val x1 = pos.getJSONArray(0).getDouble(0)
    val y1 = pos.getJSONArray(0).getDouble(1)
    val x2 = pos.getJSONArray(2).getDouble(0)
    val y2 = pos.getJSONArray(2).getDouble(1)
    if (x2 - x1 < 8 || y2 - y1 < 8) return null
    val landmarks5 = row.optJSONArray("landmarks5")
    if (landmarks5 == null || landmarks5.length() < 10) return null
    val kps = FloatArray(10) { i -> landmarks5.getDouble(i).toFloat() }
    val l106 = row.optJSONArray("landmarks106") ?: return null
    if (l106.length() < 212) return null
    val pts106 = FloatArray(212) { i -> l106.getDouble(i).toFloat() }
    val embedding = row.optJSONArray("embedding")?.let { arr ->
      DoubleArray(arr.length()) { j -> arr.getDouble(j) }
    } ?: DoubleArray(0)
    val glasses = row.optBoolean("isGlassesLike")
    val profile = !FaceQuality.topologyOk(kps)
    val lids = Lids.measureLids(rgb, pts106, kps, x2 - x1, y2 - y1, glasses, profile)
    val eyesOpen = HexFloat.d(lids["eyesOpen"])
    val crop = rgb.crop(x1.toInt(), y1.toInt(), x2.toInt(), y2.toInt())
    val sharpRaw = crop?.let { ImageMath.laplacianVariance(it) } ?: row.optDouble("sharpness", 0.0)
    return MeasuredFace(
      cx = (x1 + x2) * 0.5 / w,
      cy = (y1 + y2) * 0.5 / h,
      nx1 = x1 / w,
      ny1 = y1 / h,
      nx2 = x2 / w,
      ny2 = y2 / h,
      area = (x2 - x1) * (y2 - y1),
      minDim = min(x2 - x1, y2 - y1),
      eyesOpen = eyesOpen,
      eyeClosed = lids["closed"] == true,
      eyeUncertain = lids["uncertain"] == true || glasses || profile,
      eyesExcused = lids["excused"] == true,
      lidOpen = HexFloat.d(lids["lidOpen"]),
      looking = lookingScore(kps, lids["gaze"] as? Double),
      mouthClosed = mouthClosedScore(rgb, kps, x2 - x1, y2 - y1),
      sharpRaw = sharpRaw,
      sharp = SubjectFocus.unitSharp(sharpRaw),
      glasses = glasses,
      profile = profile,
      embedding = embedding,
    )
  }

  private fun subjectFlags(main: MeasuredFace, primaries: List<MeasuredFace>, frame: FrameRecord): List<String> {
    val flags = mutableListOf<String>()
    val look = main.looking
    val partnerOpen = primaries.any { it !== main && !it.eyeUncertain && it.eyesOpen >= OPEN_ABS }
    val mainClosed = !main.eyeUncertain && (main.eyeClosed || main.eyesOpen < BLINK_ABS + 0.08)
    if (look < 0.58) flags += "lookingAway"
    if (mainClosed && !partnerOpen) {
      if (look < 0.40 && primaries.size <= 2 && main.eyesOpen < BLINK_ABS) flags += "prayerClosedEyes"
      else flags += "subjectBlink"
    }
    if (frame.subjectSharp < 0.30) flags += "softSubject"
    return flags
  }

  private fun pickMain(sized: List<MeasuredFace>): MeasuredFace {
    if (sized.size == 1) return sized[0]
    return sized.maxWithOrNull(compareBy<MeasuredFace> { if (it.eyeUncertain) 0 else 1 }
      .thenByDescending { 0.55 * it.eyesOpen + 0.45 * it.looking }
      .thenByDescending { it.subjectness })!!
  }

  private fun subjectness(face: MeasuredFace, medianArea: Double): Double {
    val centerX = max(0.0, 1.0 - abs(face.cx - 0.50) / 0.48)
    val seated = if (face.cy in 0.46..0.80) 1.18 else 1.0
    val size = (face.area / max(medianArea, 1.0)).coerceIn(0.4, 2.2)
    val brideZone = if (face.cx in 0.48..0.70) 1.14 else 1.0
    return size * (0.30 + 0.70 * centerX) * seated * brideZone
  }

  private fun lookingScore(kps: FloatArray, irisGaze: Double?): Double {
    val leX = kps[0].toDouble(); val leY = kps[1].toDouble()
    val reX = kps[2].toDouble(); val reY = kps[3].toDouble()
    val noseX = kps[4].toDouble(); val noseY = kps[5].toDouble()
    val eyeDist = hypot(reX - leX, reY - leY)
    if (eyeDist < 1e-6) return 0.5
    val eyeCx = (leX + reX) * 0.5
    val yaw = abs(noseX - eyeCx) / eyeDist
    val roll = abs((reY - leY) / max(1e-6, reX - leX))
    val yawOk = max(0.0, 1.0 - yaw / 0.28)
    val rollOk = max(0.0, 1.0 - roll / 0.35)
    val pitch = (noseY - (leY + reY) * 0.5) / eyeDist
    val pitchOk = max(0.0, 1.0 - abs(pitch - 0.40) / 0.42)
    if (irisGaze == null) {
      if (yaw >= 0.22) return (0.40 - (yaw - 0.22)).coerceIn(0.12, 0.40)
      return 0.84
    }
    if (yaw >= 0.16 && irisGaze >= 0.62) return (0.28 + 0.72 * irisGaze).coerceIn(0.0, 1.0)
    return (0.22 * yawOk + 0.10 * rollOk + 0.13 * pitchOk + 0.55 * irisGaze).coerceIn(0.0, 1.0)
  }

  private fun mouthClosedScore(rgb: Rgb, kps: FloatArray, fw: Double, fh: Double): Double {
    val mx = (kps[6] + kps[8]) * 0.5
    val my = (kps[7] + kps[9]) * 0.5
    val mouthW = abs(kps[8] - kps[6])
    val radius = max(5, max(mouthW * 0.45, fh * 0.10).toInt())
    val crop = rgb.crop((mx - radius).toInt(), (my + radius * 0.15 - radius).toInt(), (mx + radius).toInt(), (my + radius * 0.15 + radius).toInt())
      ?: return 0.6
    val mean = crop.pixels.map { ((it shr 16) and 0xff) + ((it shr 8) and 0xff) + (it and 0xff) }.average() / 3.0
    var std = 0.0
    crop.pixels.forEach { p ->
      val v = (((p shr 16) and 0xff) + ((p shr 8) and 0xff) + (p and 0xff)) / 3.0
      std += (v - mean) * (v - mean)
    }
    std = kotlin.math.sqrt(std / crop.pixels.size)
    val wide = mouthW / max(fw, 1.0)
    val smile = wide > 0.42 && mean > 90
    val talking = std > 28 && mean < 95 && !smile
    return when {
      talking -> 0.15
      smile -> 0.75
      else -> 0.9
    }
  }

  private fun colorRich(rgb: Rgb): Double {
    var satSum = 0.0
    rgb.pixels.forEach { p ->
      val r = (p shr 16) and 0xff
      val g = (p shr 8) and 0xff
      val b = p and 0xff
      val mx = max(r, max(g, b))
      val mn = min(r, min(g, b))
      satSum += if (mx == 0) 0.0 else (mx - mn).toDouble() / mx
    }
    val sat = satSum / rgb.pixels.size
    return ((sat - 0.12) / 0.45).coerceIn(0.0, 1.0)
  }

  private fun faceMap(face: MeasuredFace): JSONObject = JSONObject()
    .put("cx", face.cx)
    .put("cy", face.cy)
    .put("nx1", face.nx1)
    .put("ny1", face.ny1)
    .put("nx2", face.nx2)
    .put("ny2", face.ny2)
    .put("eyesOpen", face.eyesOpen)
    .put("looking", face.looking)

  private fun loadRgb(jpeg: File?, thumbPath: String): Rgb? {
    val file = when {
      jpeg != null && jpeg.isFile -> jpeg
      thumbPath.isNotEmpty() -> File(thumbPath)
      else -> null
    } ?: return null
    val bmp = BitmapFactory.decodeFile(file.absolutePath) ?: return null
    val rgb = Rgb.of(bmp)
    bmp.recycle()
    return rgb
  }

  private fun exifDouble(exif: JSONObject, key: String): Double? =
    if (exif.isNull(key)) null else HexFloat.d(exif.get(key))

  private fun fileNameIndex(name: String): Int? {
    val m = Regex("(\\d+)").findAll(name).lastOrNull() ?: return null
    return m.value.toIntOrNull()
  }

  private fun Double.pow2() = this * this
}