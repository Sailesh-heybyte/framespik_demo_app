package com.framespik.c3.engine.culling

import org.json.JSONObject
import kotlin.math.max
import kotlin.math.min

/**
 * UI bucket ids aligned with desktop `cullBuckets.js` and compare.assign_cull_buckets.
 */
object CullBuckets {
  val KEEPER_BUCKETS = setOf("highlight", "selected")
  val HELD_BACK = setOf("blurry", "closedEyes", "duplicate")

  fun assignCullBuckets(stacks: List<Stack>, metrics: CullMetrics = CullMetrics.DEFAULT) {
    val knobs = blinkKnobs(metrics)
    val closedBelow = knobs["closedBelow"]!!
    val repeatedBelow = knobs["repeatedBelow"]!!
    stacks.forEach { stack ->
      val isBunch = stack.frames.size > 1
      val winner = stack.frames.firstOrNull { it.isBurstWinner } ?: stack.frames.first()
      stack.frames.forEach { frame ->
        if (frame.analysisFailed) {
          frame.bucket = "maybe"
          return@forEach
        }
        val ritual = Situation.isRitual(frame)
        val hasGlasses = "coolingGlasses" in frame.flags || frame.coolingGlasses
        val eyesCount = metrics.detectEyes != false && !metrics.profile.closedEyesOk && !hasGlasses
        val mainEyes = frame.mainEyesOpen
        val eyesWeighted = frame.eyesOpenWeighted
        val closedEyes = eyesCount && !ritual && frame.faceCount > 0 && (
          "subjectBlink" in frame.flags ||
            mainEyes < closedBelow ||
            eyesWeighted < closedBelow ||
            (mainEyes < repeatedBelow && frame.personAppearances >= 2)
          )
        when {
          frame.basicStatus in setOf("rejectBlur", "rejectDecode") || frame.hardDead || Reject.hardReject(frame, metrics) ->
            frame.bucket = "blurry"
          closedEyes -> {
            frame.bucket = "closedEyes"
            if (mainEyes < closedBelow || eyesWeighted < closedBelow) {
              frame.starRating = min(frame.starRating, 2)
            }
            frame.cullRole = "Review"
          }
          frame.basicStatus == "rejectExposure" -> frame.bucket = "maybe"
          frame === winner -> assignWinnerBucket(frame, metrics, isBunch, closedEyes)
          stack.stackKind == "bracket" -> frame.bucket = if (frame.starRating >= 4) "selected" else "maybe"
          isBunch -> frame.bucket = "duplicate"
          else -> frame.bucket = "maybe"
        }
      }
      ensureGroupKeeper(stack)
    }
  }

  private fun assignWinnerBucket(frame: FrameRecord, metrics: CullMetrics, isBunch: Boolean, closedEyes: Boolean) {
    val clean = frame.basicStatus == "pass" && !frame.hardDead && !Reject.hardReject(frame, metrics) && !closedEyes
    if (isBunch) {
      when {
        clean && frame.cullRole == "Best" -> frame.bucket = if (metrics.detectHighlights) "highlight" else "selected"
        clean && frame.starRating >= 4 -> frame.bucket = "selected"
        else -> frame.bucket = "maybe"
      }
    } else {
      when {
        metrics.detectHighlights && frame.starRating >= 5 && clean && frame.mainEyesOpen >= 0.50 ->
          frame.bucket = "highlight"
        frame.starRating >= 4 && clean -> frame.bucket = "selected"
        else -> frame.bucket = "maybe"
      }
    }
  }

  private fun ensureGroupKeeper(stack: Stack) {
    if (stack.frames.size < 2) return
    val hasKeeper = stack.frames.any { it.bucket in KEEPER_BUCKETS }
    if (hasKeeper) return
    val winner = stack.frames.firstOrNull { it.isBurstWinner } ?: stack.frames.first()
    winner.bucket = "selected"
  }

  fun assignKeepRanks(stacks: List<Stack>) {
    stacks.forEach { it.frames.forEach { f -> f.keepRank = 0 } }
    val bests = stacks.flatMap { it.frames }.filter { it.isBurstWinner && it.cullRole == "Best" }
      .sortedWith(compareByDescending<FrameRecord> { it.qualityScore })
    val reviews = stacks.flatMap { it.frames }.filter { it.isBurstWinner && it.cullRole == "Review" }
      .sortedByDescending { it.qualityScore }
    bests.forEachIndexed { index, frame -> frame.keepRank = index + 1 }
    reviews.forEachIndexed { index, frame -> frame.keepRank = bests.size + index + 1 }
    stacks.forEach { stack ->
      stack.frames.forEach { frame ->
        if (frame.keepRank == 0 && frame.isBurstWinner) frame.keepRank = 10_000
      }
    }
  }

  fun bucketsForPlan(images: List<FrameRecord>, plan: JSONObject?): Map<String, String> {
    val buckets = images.associate { imageKey(it) to imageBucket(it) }.toMutableMap()
    val mode = plan?.optString("mode") ?: "auto"
    if (mode == "auto") {
      val starFloor = when (plan?.optString("strength")) {
        "extreme" -> 5
        "few" -> 4
        "more" -> 2
        else -> 3
      }
      images.forEach { image ->
        val key = imageKey(image)
        if (hasClosedFace(image)) {
          buckets[key] = "closedEyes"
          return@forEach
        }
        val current = buckets[key] ?: "maybe"
        if (current in HELD_BACK) return@forEach
        if (image.onlyTakeKept && starFloor <= 3) {
          buckets[key] = "selected"
          return@forEach
        }
        val winner = image.isBurstWinner
        val keep = winner && image.starRating >= starFloor
        buckets[key] = if (!keep) "maybe"
        else if (plan?.optBoolean("detectHighlights", true) == true &&
          (image.starRating >= 5 || (image.burstSize > 1 && current == "highlight"))
        ) "highlight"
        else "selected"
      }
      return ensureGroupKeeper(images, buckets)
    }
    if (mode != "target") return ensureGroupKeeper(images, buckets)
    val target = plan?.optInt("targetCount") ?: return ensureGroupKeeper(images, buckets)
    val eligible = images.filter {
      !hasClosedFace(it) && buckets[imageKey(it)] !in HELD_BACK
    }.sortedWith(compareBy<FrameRecord> { rankOf(it) }.thenByDescending { it.qualityScore })
    eligible.forEachIndexed { index, image ->
      val key = imageKey(image)
      buckets[key] = if (index < target) {
        if (plan.optBoolean("detectHighlights", true) && image.starRating >= 5) "highlight" else "selected"
      } else "maybe"
    }
    return ensureGroupKeeper(images, buckets)
  }

  fun hasClosedFace(image: FrameRecord): Boolean {
    if (image.bucket == "closedEyes") return true
    if ("prayerClosedEyes" in image.flags || "coolingGlasses" in image.flags || image.coolingGlasses) return false
    if ("eyesClosed" in image.aiTags || "Closed Eyes" in image.keywords || "subjectBlink" in image.flags) return true
    if (image.basicStatus == "rejectBlink") return true
    if (image.faceCount > 0) {
      if (image.mainEyesOpen < 0.45 || image.eyesOpenWeighted < 0.45) return true
    }
    return false
  }

  fun imageBucket(image: FrameRecord): String {
    if (hasClosedFace(image)) return "closedEyes"
    if (image.bucket.isNotEmpty()) return image.bucket
    if (image.cullRole == "Best") return "selected"
    return "maybe"
  }

  fun imageKey(image: FrameRecord): String =
    image.imageId.ifEmpty { image.path.ifEmpty { image.fileName } }

  fun rankOf(image: FrameRecord): Int = if (image.keepRank > 0) image.keepRank else Int.MAX_VALUE

  private fun ensureGroupKeeper(images: List<FrameRecord>, buckets: MutableMap<String, String>): Map<String, String> {
    val groups = images.filter { it.burstSize >= 2 && it.burstId.isNotEmpty() }.groupBy { it.burstId }
    groups.values.forEach { rows ->
      if (rows.any { buckets[imageKey(it)] in KEEPER_BUCKETS }) return@forEach
      val winner = rows.firstOrNull { it.isBurstWinner } ?: rows.first()
      buckets[imageKey(winner)] = "selected"
    }
    return buckets
  }
}