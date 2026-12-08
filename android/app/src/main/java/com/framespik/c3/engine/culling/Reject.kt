package com.framespik.c3.engine.culling

/** Hard reject head (desktop reject.py). */
object Reject {
  fun hardReject(frame: FrameRecord, metrics: CullMetrics = CullMetrics.DEFAULT): Boolean {
    if (frame.hardDead || frame.decodeFailed) return true
    if (frame.hardDefects.isNotEmpty()) return true
    if (frame.basicStatus == "rejectDecode") return true
    val knobs = focusKnobs(metrics)
    val faceSharp = effectiveSubjectSharp(frame, metrics.profile)
    if (frame.laplacian < knobs["lapReject"]!! && faceSharp < knobs["sharpReject"]!!) return true
    if (knobs["useMissedFlag"]!! > 0 && "missedFocus" in frame.flags && faceSharp < knobs["softReject"]!!) return true
    if (subjectFocusMissed(frame, metrics.profile) && faceSharp < knobs["softReject"]!!) return true
    if (
      metrics.profile.gazeMatters &&
      faceSharp < 0.10 &&
      frame.mainLooking < 0.40 &&
      "lookingAway" in frame.flags &&
      !Situation.isRitual(frame)
    ) return true
    if (frame.basicStatus == "rejectBlur" && metrics.focus == "strict") return true
    return false
  }
}