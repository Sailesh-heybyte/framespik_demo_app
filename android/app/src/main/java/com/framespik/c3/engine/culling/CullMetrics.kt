package com.framespik.c3.engine.culling

import org.json.JSONObject

const val BLINK_ABS = 0.28
const val OPEN_ABS = 0.48
const val CRISP_SUBJECT = 0.55

val MOMENT_FAMILIES = setOf("ceremony", "reception", "candid", "ritual")

data class ShootProfile(
  val key: String = "wedding",
  val family: String = "ceremony",
  val subjectPeople: Boolean = true,
  val focusRegion: String = "face",
  val eyeWeight: Double = 1.0,
  val closedEyesOk: Boolean = false,
  val gazeMatters: Boolean = true,
) {
  fun isPeople(): Boolean = subjectPeople
}

data class CullMetrics(
  var duplicates: String = "moderate",
  var blinks: String = "moderate",
  var focus: String = "moderate",
  var shootType: String = "",
  var detectDuplicates: Boolean = true,
  var detectEyes: Boolean? = null,
  var detectBlur: Boolean = true,
  var detectHighlights: Boolean = true,
) {
  val profile: ShootProfile = defaultProfile(shootType, detectEyes ?: true)

  companion object {
    val DEFAULT = CullMetrics()

    fun fromJson(obj: JSONObject?): CullMetrics {
      val o = obj ?: return DEFAULT
      return CullMetrics(
        duplicates = normalize(o.optString("duplicates", "moderate")),
        blinks = normalize(o.optString("blinks", "moderate")),
        focus = normalize(o.optString("focus", "moderate")),
        shootType = o.optString("shootType", ""),
        detectDuplicates = o.optBoolean("detectDuplicates", true),
        detectEyes = if (o.has("detectEyes")) o.optBoolean("detectEyes") else null,
        detectBlur = o.optBoolean("detectBlur", true),
        detectHighlights = o.optBoolean("detectHighlights", true),
      )
    }

    private fun normalize(value: String): String =
      when (value.trim().lowercase()) {
        "lenient", "moderate", "strict" -> value.trim().lowercase()
        else -> "moderate"
      }

    private fun defaultProfile(shootType: String, eyesOn: Boolean): ShootProfile {
      val lower = shootType.lowercase()
      val ritual = lower.contains("haldi") || lower.contains("ritual") || lower.contains("newborn")
      return ShootProfile(
        closedEyesOk = ritual && !eyesOn,
        family = when {
          lower.contains("reception") -> "reception"
          lower.contains("candid") -> "candid"
          ritual -> "ritual"
          else -> "ceremony"
        },
      )
    }
  }

  fun toJson(): JSONObject = JSONObject()
    .put("duplicates", duplicates)
    .put("blinks", blinks)
    .put("focus", focus)
    .put("shootType", shootType)
    .put("detectDuplicates", detectDuplicates)
    .put("detectEyes", detectEyes ?: profile.closedEyesOk.not())
    .put("detectBlur", detectBlur)
    .put("detectHighlights", detectHighlights)
}

fun blinkKnobs(metrics: CullMetrics = CullMetrics.DEFAULT): Map<String, Double> {
  val base = when (metrics.blinks) {
    "lenient" -> mapOf(
      "eyeFloor" to 0.22,
      "standingGroup" to 0.0,
      "partialCounts" to 0.0,
      "closedBelow" to 0.30,
      "repeatedBelow" to 0.30,
      "blinkLidBelow" to 0.28,
      "excusedLidBelow" to 0.0,
    )
    "strict" -> mapOf(
      "eyeFloor" to 0.48,
      "standingGroup" to 1.0,
      "partialCounts" to 1.0,
      "closedBelow" to 0.52,
      "repeatedBelow" to 0.55,
      "blinkLidBelow" to 1.0,
      "excusedLidBelow" to 0.45,
    )
    else -> mapOf(
      "eyeFloor" to 0.48,
      "standingGroup" to 1.0,
      "partialCounts" to 0.0,
      "closedBelow" to 0.45,
      "repeatedBelow" to 0.48,
      "blinkLidBelow" to 1.0,
      "excusedLidBelow" to BLINK_ABS,
    )
  }
  val out = base.toMutableMap()
  if (metrics.detectEyes == false) {
    out["rejectOnBlink"] = 0.0
  } else {
    out["rejectOnBlink"] = 1.0
  }
  return out
}

fun focusKnobs(metrics: CullMetrics = CullMetrics.DEFAULT): Map<String, Double> {
  val base = when (metrics.focus) {
    "lenient" -> mapOf("lapReject" to 4.0, "sharpReject" to 0.08, "useMissedFlag" to 0.0, "softReject" to 0.10)
    "strict" -> mapOf("lapReject" to 10.0, "sharpReject" to 0.28, "useMissedFlag" to 1.0, "softReject" to 0.32)
    else -> mapOf("lapReject" to 6.0, "sharpReject" to 0.16, "useMissedFlag" to 1.0, "softReject" to 0.16)
  }
  return if (!metrics.detectBlur) {
    mapOf("lapReject" to 0.0, "sharpReject" to 0.0, "softReject" to 0.0, "useMissedFlag" to 0.0)
  } else base
}

fun duplicateKnobs(metrics: CullMetrics = CullMetrics.DEFAULT): Map<String, Double> = when (metrics.duplicates) {
  "lenient" -> mapOf(
    "poseGap" to 4.0, "spanMax" to 16.0, "filenameNear" to 1.0,
    "sceneA" to 10.0, "sceneD" to 12.0, "looseA" to 6.0, "looseD" to 6.0,
    "burstGap" to 4.2,
  )
  "strict" -> mapOf(
    "poseGap" to 14.0, "spanMax" to 36.0, "filenameNear" to 4.0,
    "sceneA" to 18.0, "sceneD" to 22.0, "looseA" to 10.0, "looseD" to 12.0,
    "burstGap" to 4.2,
  )
  else -> mapOf(
    "poseGap" to 12.0, "spanMax" to 30.0, "filenameNear" to 3.0,
    "sceneA" to 14.0, "sceneD" to 16.0, "looseA" to 8.0, "looseD" to 8.0,
    "burstGap" to 4.2,
  )
}

fun effectiveSubjectSharp(frame: FrameRecord, profile: ShootProfile): Double =
  if (frame.faceCount > 0 || profile.isPeople()) frame.subjectSharp else frame.salientSharp

fun subjectFound(frame: FrameRecord, profile: ShootProfile): Boolean =
  frame.salientFound || (profile.isPeople() && frame.faceCount > 0)

fun subjectFocusMissed(frame: FrameRecord, profile: ShootProfile): Boolean =
  frame.missedSubjectFocus && subjectFound(frame, profile)

fun faceYaw(kps: FloatArray): Double {
  if (kps.size < 6) return 0.0
  val leX = kps[0].toDouble(); val reX = kps[2].toDouble(); val noseX = kps[4].toDouble()
  val leY = kps[1].toDouble(); val reY = kps[3].toDouble()
  val eyeDist = kotlin.math.hypot(reX - leX, reY - leY)
  if (eyeDist < 1e-6) return 0.0
  return kotlin.math.abs(noseX - (leX + reX) * 0.5) / eyeDist
}

fun steadyOpen(score: Double): Double = if (score >= 0.84) 1.0 else score