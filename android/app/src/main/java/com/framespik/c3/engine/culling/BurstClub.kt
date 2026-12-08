package com.framespik.c3.engine.culling

import java.text.SimpleDateFormat
import java.util.Locale
import java.util.TimeZone
import kotlin.math.abs
import kotlin.math.max
import kotlin.math.min

/** Duplicate grouping via perceptual hashes (desktop bursts.py hash fallback). */
object BurstClub {
  private const val COLOR_SCENE_MIN = 0.88

  fun hamming64(left: Long, right: Long): Int = java.lang.Long.bitCount(left xor right)

  fun hashesMatch(a1: Long, d1: Long, a2: Long, d2: Long): Boolean =
    hamming64(a1, a2) <= 5 && hamming64(d1, d2) <= 5

  fun sceneSimilar(a1: Long, d1: Long, a2: Long, d2: Long, maxA: Int, maxD: Int): Boolean =
    hamming64(a1, a2) <= maxA && hamming64(d1, d2) <= maxD

  fun colorCorr(left: DoubleArray, right: DoubleArray): Double {
    if (left.isEmpty() || left.size != right.size) return 0.0
    val a = left.map { it - left.average() }
    val b = right.map { it - right.average() }
    val denom = kotlin.math.sqrt(a.sumOf { it * it } * b.sumOf { it * it })
    if (denom < 1e-9) return 0.0
    return a.zip(b).sumOf { it.first * it.second } / denom
  }

  fun clubFrames(frames: List<FrameRecord>, metrics: CullMetrics = CullMetrics.DEFAULT): List<Stack> {
    val ordered = frames.sortedWith(compareBy<FrameRecord> {
      captureMs(it) ?: Long.MAX_VALUE
    }.thenBy { it.fileName })
    if (ordered.isEmpty()) return emptyList()
    if (!metrics.detectDuplicates) return ordered.map { finishStack(mutableListOf(it)) }
    val knobs = duplicateKnobs(metrics)
    val stacks = mutableListOf<Stack>()
    var current = mutableListOf(ordered[0])
    val recentGaps = mutableListOf<Double>()
    for (i in 0 until ordered.size - 1) {
      val prev = ordered[i]
      val next = ordered[i + 1]
      val gap = gapSeconds(prev, next)
      val gapMax = adaptiveGapSeconds(recentGaps)
      if (shouldJoin(prev, next, gap, gapMax, current, knobs)) {
        if (gap != null) {
          recentGaps += gap
          if (recentGaps.size > 8) recentGaps.removeAt(0)
        }
        current += next
      } else {
        stacks += finishStack(current)
        current = mutableListOf(next)
        recentGaps.clear()
      }
    }
    stacks += finishStack(current)
    return stacks
  }

  fun applyStackRoles(stacks: List<Stack>, metrics: CullMetrics = CullMetrics.DEFAULT) {
    stacks.forEach { stack ->
      val kind = stack.stackKind
      val winnerI = pickWinnerIndex(stack.frames, kind)
      stack.frames.forEachIndexed { i, frame ->
        frame.burstId = stack.burstId
        frame.burstIndex = i
        frame.burstSize = stack.frames.size
        frame.stackKind = kind
        frame.isBurstWinner = i == winnerI
        frame.axes["burstPeak"] = if (frame.isBurstWinner || kind == "bracket" || kind == "panorama") 1.0 else 0.4
      }
      if (stack.frames.size > 1) {
        val winner = stack.frames[winnerI]
        winner.reason = "Best of this moment — fewest subject defects."
      }
    }
  }

  fun burstWinnerKey(frame: FrameRecord): List<Comparable<*>> {
    val hasBlink = if ("subjectBlink" in frame.flags || frame.closedPrimaryCount > 0) 1 else 0
    val eyes = frame.mainEyesOpen
    return listOf(
      -frame.closedPrimaryCount,
      -hasBlink,
      if (eyes >= OPEN_ABS) 1 else 0,
      if (frame.mainLooking >= 0.58) 1 else 0,
      -frame.standingClosedCount,
      steadyOpen(eyes),
      frame.mainLooking,
      eyes,
      frame.standingEyesMin,
      frame.judgeScore,
    )
  }

  private fun pickWinnerIndex(frames: List<FrameRecord>, kind: String): Int {
    if (kind == "bracket") {
      return frames.indices.minByOrNull { abs(frames[it].exposureBias ?: 99.0) } ?: 0
    }
    return frames.indices.maxByOrNull { i ->
      val f = frames[i]
      f.judgeScore + f.mainEyesOpen * 18.0 - f.closedPrimaryCount * 14.0 - f.standingClosedCount * 4.0 +
        if (f.mainEyesOpen >= OPEN_ABS) 6.0 else 0.0
    } ?: 0
  }

  private fun finishStack(frames: MutableList<FrameRecord>): Stack {
    val kind = classifyStackKind(frames)
    val id = frames.minOfOrNull { imageId(it.path) } ?: imageId(frames.first().path)
    return Stack(burstId = id, stackKind = kind, frames = frames)
  }

  private fun classifyStackKind(frames: List<FrameRecord>): String {
    if (frames.size < 2) return "single"
    val evs = frames.mapNotNull { it.exposureBias }
    if (evs.size >= 2 && evs.maxOrNull()!! - evs.minOrNull()!! >= 0.9) return "bracket"
    val focals = frames.mapNotNull { it.focalLength }
    if (focals.size >= 2 && focals.maxOrNull()!! - focals.minOrNull()!! >= 8.0) return "panorama"
    return "burst"
  }

  private fun shouldJoin(
    previous: FrameRecord,
    next: FrameRecord,
    gap: Double?,
    gapMax: Double,
    current: List<FrameRecord>,
    knobs: Map<String, Double>,
  ): Boolean {
    if (previous.decodeFailed || next.decodeFailed) return false
    if ((previous.camera ?: "") != (next.camera ?: "")) return false
    if (!similarDims(previous, next)) return false
    val span = gapSeconds(current.first(), next)
    if (span != null && span > knobs.getValue("spanMax")) return false
    if (gap == null) {
      return filenameNear(previous, next, knobs["filenameNear"]!!.toInt()) &&
        hashesMatch(previous.ahash, previous.dhash, next.ahash, next.dhash)
    }
    if (gap > min(knobs["poseGap"]!!, 12.0)) return false
    val tight = hashesMatch(previous.ahash, previous.dhash, next.ahash, next.dhash)
    if (tight && gap <= max(gapMax, 2.0)) return true
    val near = filenameNear(previous, next, knobs["filenameNear"]!!.toInt())
    val scene = sceneSimilar(
      previous.ahash, previous.dhash, next.ahash, next.dhash,
      knobs["sceneA"]!!.toInt(), knobs["sceneD"]!!.toInt(),
    )
    val color = colorCorr(previous.colorSig, next.colorSig) >= COLOR_SCENE_MIN
  val loose = hamming64(previous.ahash, next.ahash) <= knobs["looseA"]!!.toInt() &&
      hamming64(previous.dhash, next.dhash) <= knobs["looseD"]!!.toInt()
    if (near && gap <= knobs["poseGap"]!! && (scene || loose)) return true
    if (scene && color && gap <= knobs["poseGap"]!!) return true
    val burstGap = min(knobs["burstGap"]!!, knobs["poseGap"]!!)
    if (near && color && gap <= burstGap &&
      hamming64(previous.ahash, next.ahash) <= 20 &&
      hamming64(previous.dhash, next.dhash) <= 24
    ) return true
    return false
  }

  private fun adaptiveGapSeconds(recent: List<Double>): Double {
    if (recent.isEmpty()) return 2.0
    val mid = recent.takeLast(5).sorted()[recent.takeLast(5).size / 2]
    return when {
      mid < 0.15 -> 0.35
      mid < 0.40 -> 1.2
      else -> 2.0
    }
  }

  private fun similarDims(a: FrameRecord, b: FrameRecord): Boolean {
    if (a.width <= 0 || b.width <= 0) return true
    val wd = abs(a.width - b.width).toDouble() / max(a.width, b.width)
    val hd = abs(a.height - b.height).toDouble() / max(a.height, b.height)
    return wd <= 0.08 && hd <= 0.08
  }

  private fun filenameNear(a: FrameRecord, b: FrameRecord, window: Int): Boolean {
    val ai = a.fileNameIndex ?: return false
    val bi = b.fileNameIndex ?: return false
    return abs(ai - bi) <= window
  }

  private fun gapSeconds(a: FrameRecord, b: FrameRecord): Double? {
    val ta = captureMs(a) ?: return null
    val tb = captureMs(b) ?: return null
    return abs(tb - ta) / 1000.0
  }

  private fun captureMs(frame: FrameRecord): Long? {
    val text = frame.capturedAt ?: return null
    return try {
      val fmt = SimpleDateFormat("yyyy-MM-dd'T'HH:mm:ss", Locale.US).apply {
        timeZone = TimeZone.getDefault()
      }
      fmt.parse(text.replace(' ', 'T').take(19))?.time
        ?: SimpleDateFormat("yyyy-MM-dd HH:mm:ss", Locale.US).parse(text.take(19))?.time
    } catch (_: Throwable) {
      null
    }
  }
}