package com.framespik.c3.engine.culling

import org.json.JSONArray
import org.json.JSONObject
import java.security.MessageDigest

/** One decoded + measured photo before and after session scoring. */
data class FrameRecord(
  var path: String = "",
  var imageId: String = "",
  var fileName: String = "",
  var fileNameIndex: Int? = null,
  var capturedAt: String? = null,
  var mtime: Double = 0.0,
  var camera: String? = null,
  var width: Int = 0,
  var height: Int = 0,
  var exposureBias: Double? = null,
  var exposureTime: Double? = null,
  var fNumber: Double? = null,
  var iso: Double? = null,
  var focalLength: Double? = null,
  var ahash: Long = 0L,
  var dhash: Long = 0L,
  var laplacian: Double = 0.0,
  var lumaMean: Double = 0.0,
  var lumaStd: Double = 0.0,
  var colorSig: DoubleArray = DoubleArray(0),
  var contentKey: String = "",
  var decodeFailed: Boolean = false,
  var analysisFailed: Boolean = false,
  var faceCount: Int = 0,
  var primaryFaceCount: Int = 0,
  var eyesOpenWeighted: Double = 0.7,
  var lookingStraight: Double = 0.7,
  var mouthClosed: Double = 0.7,
  var smileScore: Double = 0.0,
  var subjectSharp: Double = 0.7,
  var subjectSharpRaw: Double = 0.0,
  var groupEyesOpenRate: Double = 1.0,
  var closedPrimaryCount: Int = 0,
  var colorRich: Double = 0.5,
  var salientSharp: Double = 0.0,
  var salientBackgroundSharp: Double = 0.0,
  var salientFocusRatio: Double = 1.0,
  var salientCoverage: Double = 0.0,
  var salientFound: Boolean = false,
  var missedSubjectFocus: Boolean = false,
  var wholeFrameSoft: Boolean = false,
  var focusRegion: String = "",
  var flags: MutableList<String> = mutableListOf(),
  var judgeScore: Double = 0.0,
  var reason: String = "",
  var burstId: String = "",
  var burstIndex: Int = 0,
  var burstSize: Int = 1,
  var isBurstWinner: Boolean = true,
  var stackKind: String = "single",
  var qualityScore: Double = 0.0,
  var starRating: Int = 0,
  var axes: MutableMap<String, Double> = mutableMapOf(),
  var hardDead: Boolean = false,
  var situation: String = "",
  var composeScore: Double = 0.55,
  var crownConfident: Boolean = true,
  var bucket: String = "",
  var keepRank: Int = 0,
  var basicStatus: String = "pass",
  var basicReason: String = "",
  var cullRole: String = "",
  var keywords: MutableList<String> = mutableListOf(),
  var aiTags: MutableList<String> = mutableListOf(),
  var mainEyesOpen: Double = 0.7,
  var mainLooking: Double = 0.7,
  var standingEyesMin: Double = 1.0,
  var standingClosedCount: Int = 0,
  var eyeBandMean: Double = 0.0,
  var eyeUncertain: Boolean = false,
  var eyesUnconfirmed: Boolean = false,
  var onlyTakeKept: Boolean = false,
  var coolingGlasses: Boolean = false,
  var layerPassed: Int = 0,
  var layerScore: Double = 0.0,
  var hardDefects: MutableList<String> = mutableListOf(),
  var faceMaps: MutableList<JSONObject> = mutableListOf(),
  var personAppearances: Int = 0,
  var personId: String = "",
  var importantPerson: Boolean = false,
)

data class Stack(
  var burstId: String,
  var stackKind: String,
  val frames: MutableList<FrameRecord>,
)

fun imageId(path: String): String {
  val norm = path.replace('\\', '/')
  val digest = MessageDigest.getInstance("SHA-256").digest(norm.toByteArray(Charsets.UTF_8))
  return digest.take(12).joinToString("") { "%02x".format(it) }
}

fun FrameRecord.toJson(): JSONObject = JSONObject()
  .put("imageId", imageId)
  .put("path", path)
  .put("fileName", fileName)
  .put("capturedAt", capturedAt)
  .put("camera", camera)
  .put("width", width)
  .put("height", height)
  .put("exposureBias", exposureBias)
  .put("exposureTime", exposureTime)
  .put("fNumber", fNumber)
  .put("iso", iso)
  .put("focalLength", focalLength)
  .put("burstId", burstId)
  .put("burstIndex", burstIndex)
  .put("burstSize", burstSize)
  .put("isBurstWinner", isBurstWinner)
  .put("stackKind", stackKind)
  .put("starRating", starRating)
  .put("hardDefects", JSONArray(hardDefects))
  .put("qualityScore", Math.round(qualityScore * 100.0) / 100.0)
  .put("axes", JSONObject().apply { axes.forEach { (k, v) -> put(k, Math.round(v * 1000.0) / 1000.0) } })
  .put("hardDead", hardDead)
  .put("decodeFailed", decodeFailed)
  .put("analysisFailed", analysisFailed)
  .put("laplacian", Math.round(laplacian * 100.0) / 100.0)
  .put("faceCount", faceCount)
  .put("eyesOpenWeighted", Math.round(eyesOpenWeighted * 1000.0) / 1000.0)
  .put("lookingStraight", Math.round(lookingStraight * 1000.0) / 1000.0)
  .put("mainEyesOpen", Math.round(mainEyesOpen * 1000.0) / 1000.0)
  .put("mainLooking", Math.round(mainLooking * 1000.0) / 1000.0)
  .put("subjectSharp", Math.round(subjectSharp * 1000.0) / 1000.0)
  .put("groupEyesOpenRate", Math.round(groupEyesOpenRate * 1000.0) / 1000.0)
  .put("closedPrimaryCount", closedPrimaryCount)
  .put("flags", JSONArray(flags))
  .put("judgeScore", Math.round(judgeScore * 100.0) / 100.0)
  .put("reason", reason)
  .put("situation", situation)
  .put("bucket", bucket)
  .put("keepRank", keepRank)
  .put("basicStatus", basicStatus)
  .put("basicReason", basicReason)
  .put("cullRole", cullRole)
  .put("keywords", JSONArray(keywords))
  .put("aiTags", JSONArray(aiTags))
  .put("faces", JSONArray(faceMaps))
  .put("missedSubjectFocus", missedSubjectFocus)
  .put("onlyTakeKept", onlyTakeKept)
  .put("coolingGlasses", coolingGlasses)
  .put("lookingAtCamera", mainLooking >= 0.62)