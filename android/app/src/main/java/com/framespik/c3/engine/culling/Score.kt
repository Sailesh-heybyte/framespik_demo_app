package com.framespik.c3.engine.culling

import kotlin.math.max
import kotlin.math.min

/** Absolute stars and quality mix (desktop score.py, trimmed for on-device). */
object Score {
  private const val LUMA_LOW = 8.0
  private const val LUMA_HIGH = 248.0
  private const val LUMA_FLAT = 8.0
  private const val LAP_DEAD = 2.0
  private const val REVIEW_STRONG = 70.0
  private const val REVIEW_FAIR = 48.0

  fun scoreSession(stacks: List<Stack>, metrics: CullMetrics = CullMetrics.DEFAULT) {
    val frames = stacks.flatMap { it.frames }
    markHardDead(frames)
    fillBaseAxes(frames, metrics.profile)
    frames.forEach { frame ->
      frame.situation = Situation.classifyFrame(frame)
    }
    BasicCull.applyBasicCull(stacks, metrics)
    Judge.judgeStacks(stacks)
    BurstClub.applyStackRoles(stacks, metrics)
    frames.forEach { frame -> frame.qualityScore = mix(frame, metrics.profile) }
    assignStars(stacks, metrics)
    CullBuckets.assignCullBuckets(stacks, metrics)
    CullBuckets.assignKeepRanks(stacks)
  }

  private fun markHardDead(frames: List<FrameRecord>) {
    frames.forEach { frame ->
      if (frame.decodeFailed) {
        frame.hardDead = true
        return@forEach
      }
      val flat = frame.lumaStd < LUMA_FLAT
      val crushed = frame.lumaMean < LUMA_LOW || frame.lumaMean > LUMA_HIGH
      val mush = frame.laplacian < LAP_DEAD
      frame.hardDead = (crushed && flat) || mush
    }
  }

  private fun rankedSharp(frame: FrameRecord, profile: ShootProfile): Double {
    val unit = effectiveSubjectSharp(frame, profile)
    val raw = frame.subjectSharpRaw
    if (frame.faceCount > 0 && profile.isPeople() && profile.focusRegion == "face" && raw > 0.0) {
      return SubjectFocus.rankSharp(raw)
    }
    return unit
  }

  private fun fillBaseAxes(frames: List<FrameRecord>, profile: ShootProfile) {
    val laps = frames.filter { !it.decodeFailed }.map { it.laplacian }
    val (lo, hi) = clipRange(laps)
    frames.forEach { frame ->
      if (frame.decodeFailed) {
        frame.axes.clear()
        listOf("technical", "exposure", "burstPeak", "eyes", "look", "mouth", "subjectSharp", "color").forEach {
          frame.axes[it] = 0.0
        }
        return@forEach
      }
      val sharp = rankedSharp(frame, profile)
      var technical = unit(frame.laplacian, lo, hi)
      if (frame.faceCount > 0 || (!profile.isPeople() && subjectFound(frame, profile))) {
        technical = 0.35 * technical + 0.65 * sharp
      }
      frame.axes["technical"] = technical
      frame.axes["exposure"] = exposureOk(frame.lumaMean, frame.lumaStd)
      frame.axes["eyes"] = frame.eyesOpenWeighted
      frame.axes["look"] = frame.lookingStraight
      frame.axes["mouth"] = expressionScore(frame)
      frame.axes["subjectSharp"] = sharp
      frame.axes["color"] = frame.colorRich
      frame.axes["burstPeak"] = frame.axes.getOrDefault("burstPeak", 0.7)
      frame.qualityScore = mix(frame, profile)
    }
  }

  private fun mix(frame: FrameRecord, profile: ShootProfile): Double {
    val technical = frame.axes.getOrDefault("technical", 0.0)
    val exposure = frame.axes.getOrDefault("exposure", 0.0)
    val burstPeak = frame.axes.getOrDefault("burstPeak", 0.0)
    val sharp = rankedSharp(frame, profile)
    if (!profile.isPeople()) {
      return 100.0 * (0.42 * technical + 0.30 * exposure + 0.28 * sharp)
    }
    if (frame.faceCount == 0) {
      return 100.0 * (0.50 * technical + 0.30 * exposure + 0.20 * burstPeak)
    }
    val gazeScale = if (profile.gazeMatters) 1.0 else 0.35
    val values = mapOf(
      "technical" to technical,
      "exposure" to exposure,
      "burstPeak" to burstPeak,
      "mainEyesOpen" to frame.mainEyesOpen,
      "mainLooking" to frame.mainLooking,
      "standingEyesMin" to frame.standingEyesMin,
      "groupEyesOpenRate" to frame.groupEyesOpenRate,
      "subjectSharp" to sharp,
      "colorRich" to frame.colorRich,
      "mouthClosed" to expressionScore(frame),
    )
    val weights = mapOf(
      "technical" to 0.12,
      "exposure" to 0.08,
      "burstPeak" to 0.06,
      "mainEyesOpen" to 0.22 * profile.eyeWeight,
      "mainLooking" to 0.16 * gazeScale,
      "standingEyesMin" to 0.14 * profile.eyeWeight,
      "groupEyesOpenRate" to 0.08 * profile.eyeWeight,
      "subjectSharp" to 0.06,
      "colorRich" to 0.04,
      "mouthClosed" to 0.04,
    )
    val total = weights.values.sum().coerceAtLeast(1e-6)
    return 100.0 * weights.entries.sumOf { (k, w) -> values.getValue(k) * w } / total
  }

  private fun expressionScore(frame: FrameRecord): Double {
    val closed = frame.mouthClosed
    if (frame.situation in setOf("action", "candid", "ritual")) {
      return max(closed, 0.95 * (1.0 - closed))
    }
    return closed
  }

  private fun assignStars(stacks: List<Stack>, metrics: CullMetrics) {
    stacks.forEach { stack ->
      val keeperOk = stack.frames.any { isUsableKeeper(it, metrics) }
      stack.frames.forEach { frame ->
        frame.keywords = keywordTags(frame)
        frame.aiTags = aiTags(frame)
        if (frame.analysisFailed) {
          frame.starRating = 2
          frame.cullRole = "Review"
          frame.reason = "This photo could not be analysed. Please check it by hand."
          return@forEach
        }
        if (Reject.hardReject(frame, metrics)) {
          frame.starRating = 1
          frame.cullRole = "Rejected"
        } else if (
          frame.isBurstWinner && keeperOk && frame.basicStatus == "pass" &&
          frame.crownConfident && canBeBest(frame, stack, metrics)
        ) {
          frame.starRating = capSubjectStar(frame, 5, metrics)
          frame.cullRole = if (frame.starRating >= 5) "Best" else "Review"
        } else {
          frame.starRating = reviewStar(frame, metrics)
          if (stack.frames.size >= 2 && !frame.isBurstWinner) frame.starRating = min(3, frame.starRating)
          frame.cullRole = "Review"
        }
      }
    }
  }

  private fun reviewStar(frame: FrameRecord, metrics: CullMetrics): Int {
    var star = when {
      frame.qualityScore >= REVIEW_STRONG -> 4
      frame.qualityScore >= REVIEW_FAIR -> 3
      else -> 2
    }
    if (frame.basicStatus != "pass") {
      star = min(star, if (frame.basicStatus == "rejectBlur") 2 else 3)
    }
    return max(2, min(4, capSubjectStar(frame, star, metrics)))
  }

  private fun canBeBest(frame: FrameRecord, stack: Stack, metrics: CullMetrics): Boolean {
    val profile = metrics.profile
    val eyesCount = metrics.detectEyes != false && profile.eyeWeight > 0 && !profile.closedEyesOk
    val knobs = blinkKnobs(metrics)
    if (eyesCount && !Situation.isRitual(frame) && !frame.coolingGlasses && frame.faceCount > 0) {
      if (frame.basicStatus == "rejectBlink" || "subjectBlink" in frame.flags) return false
      if (frame.mainEyesOpen < knobs["closedBelow"]!!) return false
      if (stack.frames.size == 1 && frame.mainEyesOpen < 0.50) return false
    }
    return isUsableKeeper(frame, metrics)
  }

  private fun isUsableKeeper(frame: FrameRecord, metrics: CullMetrics): Boolean {
    val profile = metrics.profile
    val eyesCount = metrics.detectEyes != false && profile.eyeWeight > 0.0 && !profile.closedEyesOk
    if (Reject.hardReject(frame, metrics)) return false
    if (Situation.isRitual(frame)) return true
    if (!profile.isPeople()) return true
    if (frame.faceCount == 0) return false
    if (!eyesCount || frame.coolingGlasses) return true
    if (frame.mainEyesOpen < 0.48) return false
    if (frame.faceCount >= 3) return true
    if (frame.mainLooking < 0.50) return false
    return true
  }

  private fun capSubjectStar(frame: FrameRecord, star: Int, metrics: CullMetrics): Int {
    var value = star
    val profile = metrics.profile
    val knobs = blinkKnobs(metrics)
    val eyesCount = metrics.detectEyes != false && profile.eyeWeight > 0 && !profile.closedEyesOk
    if (eyesCount && !Situation.isRitual(frame) && !frame.coolingGlasses && frame.faceCount > 0) {
      if (frame.mainEyesOpen < knobs["closedBelow"]!! || frame.eyesOpenWeighted < knobs["closedBelow"]!!) {
        value = min(value, 2)
      } else if ("subjectBlink" in frame.flags || frame.basicStatus == "rejectBlink") {
        value = min(value, 3)
      }
    }
    if ("softSubject" in frame.flags) value = min(value, 2)
    if ("missedFocus" in frame.flags || subjectFocusMissed(frame, profile)) value = min(value, 2)
    if ("tooDark" in frame.flags || "tooBright" in frame.flags) value = min(value, 3)
    return max(1, value)
  }

  private fun keywordTags(frame: FrameRecord): MutableList<String> {
    val tags = mutableListOf<String>()
    if (frame.faceCount <= 0) tags += "NO HUMANS"
    else if ("subjectBlink" in frame.flags && frame.mainEyesOpen < 0.40 && !Situation.isRitual(frame)) tags += "Closed Eyes"
    else if (frame.mainEyesOpen >= 0.48 && frame.mainLooking >= 0.35) tags += "Open Eyes"
    else tags += "Partially Closed Eyes"
    if ("missedFocus" in frame.flags) tags += "Out of Focus"
    else if ("softSubject" in frame.flags || (frame.faceCount > 0 && frame.subjectSharp < 0.42)) tags += "Partial Out Of Focus"
    else tags += "Perfect Focus"
    return tags
  }

  private fun aiTags(frame: FrameRecord): MutableList<String> {
    val tags = mutableListOf<String>()
    if (frame.coolingGlasses) tags += "coolingGlasses"
    else if ("subjectBlink" in frame.flags || frame.mainEyesOpen < 0.45) tags += "eyesClosed"
    else if (frame.mainEyesOpen >= 0.55) tags += "eyesOpen"
    if (frame.faceCount <= 0) tags += "noHumans"
    if (frame.mainLooking < 0.45 && !frame.coolingGlasses) tags += "lookingAway"
    return tags
  }

  private fun exposureOk(mean: Double, std: Double): Double {
    if (std < 4 && (mean < 12 || mean > 244)) return 0.05
    if (mean in 55.0..200.0) return 1.0
    if (mean < 55) return max(0.1, mean / 55.0)
    return max(0.1, (255.0 - mean) / 55.0)
  }

  private fun clipRange(values: List<Double>): Pair<Double, Double> {
    if (values.isEmpty()) return 0.0 to 1.0
    val ordered = values.sorted()
    val lo = quantile(ordered, 0.08)
    val hi = quantile(ordered, 0.92)
    if (hi - lo < 1e-6) return lo to lo + 1.0
    return lo to hi
  }

  private fun quantile(ordered: List<Double>, q: Double): Double {
    if (ordered.isEmpty()) return 0.0
    val i = ((ordered.size - 1) * q).toInt().coerceIn(0, ordered.size - 1)
    return ordered[i]
  }

  private fun unit(value: Double, lo: Double, hi: Double): Double =
    ((value - lo) / (hi - lo)).coerceIn(0.0, 1.0)
}