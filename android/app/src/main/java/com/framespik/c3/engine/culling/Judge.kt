package com.framespik.c3.engine.culling

/** Pairwise moment ranking (desktop judge.py). */
object Judge {
  fun judgeStacks(stacks: List<Stack>) {
    stacks.forEach { judgeOne(it) }
  }

  private fun judgeOne(stack: Stack) {
    val frames = stack.frames.filter { !it.hardDead }.ifEmpty { stack.frames }
    if (frames.size == 1) {
      val frame = frames[0]
      frame.judgeScore = singleScore(frame)
      frame.reason = singleReason(frame)
      return
    }
    val eyes = rank(frames.map { it.eyesOpenWeighted }, higher = true)
    val sharp = rank(frames.map { it.subjectSharp }, higher = true)
    val look = rank(frames.map { it.lookingStraight }, higher = true)
    val mouth = rank(frames.map { it.mouthClosed }, higher = true)
    val color = rank(frames.map { it.colorRich }, higher = true)
    val tech = rank(frames.map { it.laplacian }, higher = true)

    frames.forEachIndexed { i, frame ->
      val notes = mutableListOf<String>()
      var defect = 0
      val ritual = Situation.isRitual(frame)
      val hasGlasses = "coolingGlasses" in frame.flags || frame.coolingGlasses
      val closed = if (hasGlasses) 0 else frame.closedPrimaryCount.coerceAtLeast(
        if ("subjectBlink" in frame.flags && frame.eyesOpenWeighted < BLINK_ABS) 1 else 0,
      )
      if (ritual && (closed > 0 || (!hasGlasses && frame.eyesOpenWeighted < BLINK_ABS))) {
        notes += "eyes closed in ritual / prayer"
      } else if (closed > 0 && frame.mainEyesOpen < OPEN_ABS) {
        defect += 12 * closed
        notes += if (closed == 1) "subject blinked" else "$closed subjects blinked"
        if ("subjectBlink" !in frame.flags) frame.flags += "subjectBlink"
      } else if (closed > 0) {
        notes += "guest blinked"
      }
      if (frame.subjectSharp < 0.32 && sharp[i] <= 0.18 && sharp.maxOrNull()!! >= 0.6) {
        defect += 2
        notes += "softer on the main faces"
        if ("softSubject" !in frame.flags) frame.flags += "softSubject"
      }
      listOf(
        "tooDark" to "very dark",
        "tooBright" to "blown light",
        "faceBurn" to "face burn",
        "redEye" to "red eye",
        "missedFocus" to "missed focus",
        "noisy" to "noisy night frame",
      ).forEach { (flag, label) ->
        if (flag in frame.flags) {
          defect += 1
          notes += label
        }
      }
      frame.judgeScore = 30.0 - 10.0 * defect + 16.0 * eyes[i] + 6.0 * frame.groupEyesOpenRate +
        2.0 * sharp[i] + 0.8 * look[i] + 0.6 * mouth[i] + 0.4 * color[i] + 0.3 * tech[i]
      frame.reason = if (notes.isEmpty()) "Same moment — weaker than the keeper on the main faces."
      else "Same moment — ${notes.joinToString(", ")}."
    }
  }

  private fun singleScore(frame: FrameRecord): Double {
    if (frame.hardDead) return 20.0
    var score = 55.0 + 15.0 * frame.axes.getOrDefault("technical", 0.0)
    if ("subjectBlink" in frame.flags && !Situation.isRitual(frame)) score -= 12
    if ("tooDark" in frame.flags || "tooBright" in frame.flags) score -= 10
    if ("faceBurn" in frame.flags || "redEye" in frame.flags) score -= 8
    return score
  }

  private fun singleReason(frame: FrameRecord): String = when {
    frame.hardDead -> "Only frame — unusable exposure or decode."
    "prayerClosedEyes" in frame.flags -> "Only frame — prayer / ritual, eyes closed on purpose."
    frame.flags.isNotEmpty() -> "Only frame in this moment — review (${frame.flags.joinToString()})."
    else -> "Only frame in this moment."
  }

  private fun rank(values: List<Double>, higher: Boolean): List<Double> {
    if (values.isEmpty()) return emptyList()
    val lo = values.minOrNull()!!
    val hi = values.maxOrNull()!!
    if (hi - lo < 1e-9) return List(values.size) { 0.5 }
    var ranked = values.map { (it - lo) / (hi - lo) }
    if (!higher) ranked = ranked.map { 1.0 - it }
    return ranked
  }
}