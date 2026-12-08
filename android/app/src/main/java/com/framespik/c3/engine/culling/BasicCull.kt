package com.framespik.c3.engine.culling

/** First-pass technical gates (desktop basic.py). */
object BasicCull {
  fun applyBasicCull(stacks: List<Stack>, metrics: CullMetrics = CullMetrics.DEFAULT) {
    stacks.forEach { stack ->
      stack.frames.forEach { frame ->
        val (status, reason) = classify(frame, metrics)
        frame.basicStatus = status
        frame.basicReason = reason
      }
    }
  }

  fun basicSurvivors(frames: List<FrameRecord>): List<FrameRecord> {
    val alive = frames.filter { !it.hardDead }
    val passed = alive.filter { it.basicStatus == "pass" }
    return passed.ifEmpty { alive.ifEmpty { frames } }
  }

  private fun classify(frame: FrameRecord, metrics: CullMetrics): Pair<String, String> {
    val flags = frame.flags.toSet()
    val profile = metrics.profile
    if (frame.hardDead || frame.decodeFailed || "decodeFail" in flags) {
      return "rejectDecode" to "unreadable or crushed file"
    }
    if (focusReject(frame, flags, metrics)) {
      return "rejectBlur" to if ("motionBlur" in flags) "motion blur" else "missed focus"
    }
    if (frame.lumaMean < 18 && frame.lumaStd < 16) return "rejectExposure" to "too dark to use"
    if (frame.lumaMean > 242 || ("tooBright" in flags && frame.lumaMean > 220)) {
      return "rejectExposure" to "blown exposure"
    }
    if (accidentalBlink(frame, flags, metrics)) return "rejectBlink" to "accidental blink"
    return "pass" to "cleared technical gates"
  }

  private fun focusReject(frame: FrameRecord, flags: Set<String>, metrics: CullMetrics): Boolean {
    val knobs = focusKnobs(metrics)
    val sharp = effectiveSubjectSharp(frame, metrics.profile)
    val measured = frame.faceCount > 0 || subjectFound(frame, metrics.profile)
    if ("motionBlur" in flags && measured && sharp >= CRISP_SUBJECT) return false
    if (subjectFocusMissed(frame, metrics.profile)) return true
    if (knobs["useMissedFlag"]!! > 0 && "missedFocus" in flags && frame.laplacian < knobs["lapReject"]!!) return true
    if (frame.laplacian < knobs["lapReject"]!! && frame.lumaStd > 10) {
      if (!(measured && sharp >= knobs["sharpReject"]!!)) return true
    }
    if (frame.faceCount > 0 && "softSubject" in flags && sharp < knobs["softReject"]!!) return true
    if (sharp < knobs["sharpReject"]!! && "lookingAway" in flags) return true
    if (!metrics.profile.isPeople() && subjectFound(frame, metrics.profile) && sharp < knobs["sharpReject"]!!) {
      return true
    }
    return false
  }

  private fun accidentalBlink(frame: FrameRecord, flags: Set<String>, metrics: CullMetrics): Boolean {
    if (Situation.isRitual(frame)) return false
    val knobs = blinkKnobs(metrics)
    if (knobs["rejectOnBlink"] == 0.0) return false
    val eyeFloor = knobs["eyeFloor"]!!
    if (frame.mainEyesOpen < eyeFloor && ("subjectBlink" in flags || knobs["partialCounts"]!! > 0)) return true
    if (knobs["standingGroup"]!! > 0 && frame.standingClosedCount >= 1 && frame.faceCount >= 3) {
      val mainOpen = frame.mainEyesOpen >= OPEN_ABS && "subjectBlink" !in frame.flags
      if (!(mainOpen && metrics.profile.family in MOMENT_FAMILIES)) return true
    }
    if (knobs["partialCounts"]!! > 0 && "subjectBlink" in flags && frame.mainEyesOpen < 0.55) return true
    return false
  }
}