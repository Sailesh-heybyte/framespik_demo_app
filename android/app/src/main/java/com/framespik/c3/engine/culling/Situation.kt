package com.framespik.c3.engine.culling

object Situation {
  fun classifyFrame(frame: FrameRecord): String {
    if (isRitual(frame)) return "ritual"
    if (frame.faceCount == 0) return "scene"
    if (frame.faceCount >= 4 || (frame.faceCount >= 3 && frame.primaryFaceCount >= 3)) return "formalGroup"
    if (frame.faceCount <= 2 && frame.mainLooking >= 0.62) return "portrait"
    if (frame.faceCount <= 2 && frame.mainEyesOpen >= 0.45 && frame.mainLooking < 0.62) return "candid"
    return "candid"
  }

  fun isRitual(frame: FrameRecord): Boolean {
    if (frame.situation == "ritual") return true
    if ("prayerClosedEyes" in frame.flags) return true
    if ("yellowRitual" in frame.flags) return false // ritual cue from checks is not auto-ritual
    return frame.flags.any { it.contains("ritual", ignoreCase = true) }
  }
}