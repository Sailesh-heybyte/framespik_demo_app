package com.framespik.c3.engine.culling

import org.json.JSONArray
import org.json.JSONObject
import java.io.File

/**
 * On-device cull session: per-photo analysis (4.2) and stack scoring (4.3).
 * Writes `cull.json` beside the event folder (camelCase rows, desktop-compatible).
 */
object CullSession {
  fun analyzePhoto(eventDir: File, photo: JSONObject): FrameRecord {
    val id = photo.getString("id")
    val jpegName = File(photo.optString("jpegPath", "")).name
    val imaging = File(eventDir, "analysis/$jpegName.imaging.json")
    val faces = File(eventDir, "faces/$id.json")
    val jpeg = photo.optString("jpegPath").takeIf { it.isNotEmpty() }?.let { File(it) }
    return PhotoAnalyze.analyzePhoto(photo, imaging.takeIf { it.isFile }, faces.takeIf { it.isFile }, jpeg)
  }

  fun runSession(
    eventDir: File,
    photos: JSONArray,
    metrics: CullMetrics = CullMetrics.DEFAULT,
  ): JSONObject {
    val frames = mutableListOf<FrameRecord>()
    for (i in 0 until photos.length()) {
      val photo = photos.getJSONObject(i)
      if (!photo.has("jpegPath")) continue
      frames += analyzePhoto(eventDir, photo)
    }
    val stacks = BurstClub.clubFrames(frames, metrics)
    stacks.forEach { stack ->
      stack.burstId = stack.frames.minOfOrNull { imageId(it.path) } ?: stack.burstId
    }
    Score.scoreSession(stacks, metrics)
    val images = stacks.flatMap { it.frames }.map { it.toJson() }
    val payload = JSONObject()
      .put("imageCount", images.size)
      .put("stackCount", stacks.size)
      .put("winnerCount", images.count { it.optBoolean("isBurstWinner") })
      .put("burstStackCount", stacks.count { it.frames.size > 1 })
      .put("basicRejectCount", images.count { it.optString("basicStatus") != "pass" })
      .put("analysisFailedCount", images.count { it.optBoolean("analysisFailed") })
      .put("metrics", metrics.toJson())
      .put("images", JSONArray(images))
      .put(
        "stacks",
        JSONArray(stacks.map { stack ->
          JSONObject()
            .put("burstId", stack.burstId)
            .put("stackKind", stack.stackKind)
            .put("imageIds", JSONArray(stack.frames.map { it.imageId }))
        }),
      )
    File(eventDir, "cull.json").writeText(payload.toString(2))
    return payload
  }

  /** Re-score when metrics change; reuses prior per-photo measurements if present. */
  fun runSessionFromFrames(frames: List<FrameRecord>, eventDir: File, metrics: CullMetrics): JSONObject {
    frames.forEach { frame ->
      frame.burstId = ""
      frame.burstIndex = 0
      frame.burstSize = 1
      frame.isBurstWinner = true
      frame.stackKind = "single"
      frame.bucket = ""
      frame.keepRank = 0
      frame.starRating = 0
      frame.cullRole = ""
      frame.basicStatus = "pass"
    }
    val stacks = BurstClub.clubFrames(frames, metrics)
    stacks.forEach { it.burstId = it.frames.minOfOrNull { f -> imageId(f.path) } ?: it.burstId }
    Score.scoreSession(stacks, metrics)
    val images = stacks.flatMap { it.frames }.map { it.toJson() }
    val payload = JSONObject()
      .put("imageCount", images.size)
      .put("stackCount", stacks.size)
      .put("metrics", metrics.toJson())
      .put("images", JSONArray(images))
    File(eventDir, "cull.json").writeText(payload.toString(2))
    return payload
  }
}