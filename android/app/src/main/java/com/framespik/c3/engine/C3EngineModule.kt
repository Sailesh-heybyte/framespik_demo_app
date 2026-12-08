package com.framespik.c3.engine

import android.content.ActivityNotFoundException
import android.content.ComponentName
import android.content.Intent
import android.os.Build
import android.os.StatFs
import android.provider.Settings
import com.facebook.react.bridge.Arguments
import com.facebook.react.bridge.Promise
import com.facebook.react.bridge.ReactApplicationContext
import com.framespik.c3.fpk.FpkNative
import org.json.JSONArray
import org.json.JSONObject
import java.io.File
import java.util.concurrent.Executors

/**
 * The native photo engine, seen from JavaScript (src/native/NativeC3Engine.ts).
 * Thin: every call goes to Engine; engine events come back through onEngineEvent as JSON.
 */
class C3EngineModule(reactContext: ReactApplicationContext) : NativeC3EngineSpec(reactContext) {

  private val cullJobs = Executors.newSingleThreadExecutor()

  init {
    Engine.init(reactContext)
    Engine.emitter = { json -> emitOnEngineEvent(json) }
  }

  override fun getName(): String = NAME

  override fun invalidate() {
    Engine.emitter = null
    super.invalidate()
  }

  override fun getEngineInfo(promise: Promise) {
    val stats = StatFs((reactApplicationContext.getExternalFilesDir(null) ?: reactApplicationContext.filesDir).absolutePath)
    val info = Arguments.createMap().apply {
      putString("version", VERSION)
      putString("device", "${Build.MANUFACTURER} ${Build.MODEL}")
      putDouble("cores", Runtime.getRuntime().availableProcessors().toDouble())
      putDouble("freeBytes", stats.availableBytes.toDouble())
    }
    promise.resolve(info)
  }

  override fun startReceiving(eventId: String, eventName: String, promise: Promise) {
    try {
      val info = Engine.startReceiving(eventId, eventName)
      ReceiverService.start(reactApplicationContext)
      promise.resolve(info.toString())
    } catch (e: Exception) {
      promise.reject("receiver_failed", e.message ?: "Could not start the camera receiver", e)
    }
  }

  override fun stopReceiving(promise: Promise) {
    Engine.stopReceiving()
    if (Engine.isUploading) ReceiverService.update(reactApplicationContext) else ReceiverService.stop(reactApplicationContext)
    promise.resolve(null)
  }

  override fun getReceiverInfo(promise: Promise) {
    promise.resolve(Engine.receiverInfo().toString())
  }

  override fun openEvent(eventId: String, eventName: String, promise: Promise) {
    try {
      Engine.openEvent(eventId, eventName)
      promise.resolve(Engine.eventState(eventId).toString())
    } catch (e: Exception) {
      promise.reject("event_failed", e.message ?: "Could not open the event", e)
    }
  }

  override fun getFaces(photoId: String, promise: Promise) {
    try {
      promise.resolve(Engine.faces(photoId).toString())
    } catch (e: Exception) {
      promise.reject("faces_failed", e.message ?: "Could not read the faces", e)
    }
  }

  override fun startUpload(cloudUrl: String, promise: Promise) {
    try {
      Engine.startUpload(cloudUrl)
      promise.resolve(Engine.uploadInfo().toString())
    } catch (e: Exception) {
      promise.reject("upload_failed", e.message ?: "Could not start the upload", e)
    }
  }

  override fun cancelUpload() {
    Engine.cancelUpload()
  }

  override fun getUploadInfo(promise: Promise) {
    promise.resolve(Engine.uploadInfo().toString())
  }

  override fun retryModels() {
    Engine.retryModels()
  }

  override fun startCull(optionsJson: String, promise: Promise) {
    cullJobs.execute {
      try {
        val strictness = JSONObject(optionsJson).optString("strictness", "M")
        Engine.runJudge(strictness)
        val session = uiCullSession(strictness)
        emitOnEngineEvent(
          JSONObject(session.toString())
            .put("type", "cull")
            .put("eventId", currentEventId())
            .toString(),
        )
        promise.resolve(session.toString())
      } catch (e: Exception) {
        promise.reject("cull_failed", e.message ?: "Cull failed", e)
      }
    }
  }

  override fun getCullSession(promise: Promise) {
    try {
      promise.resolve(uiCullSession().toString())
    } catch (e: Exception) {
      promise.reject("cull_session_failed", e.message ?: "Could not read cull session", e)
    }
  }

  override fun setCullDecision(photoId: String, decisionJson: String, promise: Promise) {
    try {
      val decision = JSONObject(decisionJson)
      val bucket = if (decision.has("bucketOverride")) decision.getString("bucketOverride") else ""
      val star = if (decision.has("starRating")) decision.getInt("starRating") else 0
      val role = when {
        bucket == "highlight" || bucket == "selected" || star >= 5 -> "Best"
        bucket == "blurry" || bucket == "closedEyes" || star == 1 -> "Rejected"
        bucket.isNotEmpty() || star in 2..4 -> "Review"
        else -> ""
      }
      Engine.setCullDecision(photoId, role, star, bucket)
      promise.resolve(uiCullSession().toString())
    } catch (e: Exception) {
      promise.reject("cull_decision_failed", e.message ?: "Could not save decision", e)
    }
  }

  override fun startAutoEdit(optionsJson: String, promise: Promise) {
    cullJobs.execute {
      try {
        val options = JSONObject(optionsJson)
        val scope = options.optString("scope", "keepers")
        val strength = options.optString("strength", "M")
        val state = Engine.eventState(currentEventId())
        val photos = state.optJSONArray("photos") ?: JSONArray()
        val previews = JSONObject()
        var processed = 0
        var total = 0
        for (i in 0 until photos.length()) {
          val photo = photos.getJSONObject(i)
          val role = photo.optString("cullRole")
          val keep = role == "Best" || photo.optInt("starRating") >= 4
          if (scope == "keepers" && !keep) continue
          total += 1
          val id = photo.getString("id")
          var editPath = photo.optString("editPath")
          var settings: JSONObject? = null
          if (editPath.isEmpty() || !File(editPath).isFile) {
            val source = photo.optString("jpegPath").ifEmpty { photo.optString("rawPath") }
            if (source.isNotEmpty()) {
              val out = File(File(eventDir(), "edits").apply { mkdirs() }, "$id.jpg")
              try {
                val written = JSONObject(FpkNative.developPhoto(source, out.absolutePath))
                settings = written
                File(File(eventDir(), "analysis").apply { mkdirs() }, "$id.edit.json").writeText(written.toString())
                editPath = out.absolutePath
              } catch (_: Throwable) {
              }
            }
          }
          if (editPath.isNotEmpty() && File(editPath).isFile) {
            Engine.recordEdit(id, editPath, settings)
            previews.put(id, editPath)
            processed += 1
          }
        }
        val payload = JSONObject()
          .put("status", "done")
          .put("strength", strength)
          .put("scope", scope)
          .put("percent", 100)
          .put("processed", processed)
          .put("total", total)
          .put("previews", previews)
        emitOnEngineEvent(
          JSONObject(payload.toString())
            .put("type", "edit")
            .put("eventId", currentEventId())
            .toString(),
        )
        promise.resolve(payload.toString())
      } catch (e: Exception) {
        promise.reject("edit_failed", e.message ?: "Auto edit failed", e)
      }
    }
  }

  override fun getEditPreview(photoId: String, promise: Promise) {
    try {
      val state = Engine.eventState(currentEventId())
      val photos = state.optJSONArray("photos") ?: JSONArray()
      for (i in 0 until photos.length()) {
        val photo = photos.getJSONObject(i)
        if (photo.optString("id") != photoId) continue
        val path = photo.optString("editPath")
        promise.resolve(
          JSONObject()
            .put("photoId", photoId)
            .put("state", if (path.isNotEmpty() && File(path).isFile) "ready" else "unavailable")
            .put("previewPath", path)
            .toString(),
        )
        return
      }
      promise.resolve(JSONObject().put("photoId", photoId).put("state", "unavailable").toString())
    } catch (e: Exception) {
      promise.reject("edit_preview_failed", e.message ?: "Could not read edit preview", e)
    }
  }

  override fun openHotspotSettings() {
    val activity = reactApplicationContext.currentActivity
    val context = activity ?: reactApplicationContext
    val tether = Intent().setComponent(ComponentName("com.android.settings", "com.android.settings.TetherSettings"))
    val fallback = Intent(Settings.ACTION_WIRELESS_SETTINGS)
    listOf(tether, fallback).forEach { intent ->
      if (activity == null) intent.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
      try {
        context.startActivity(intent)
        return
      } catch (_: ActivityNotFoundException) {
      } catch (_: SecurityException) {
      }
    }
  }

  private fun currentEventId(): String {
    val fromReceiver = Engine.receiverInfo().optString("eventId")
    if (fromReceiver.isNotEmpty()) return fromReceiver
    val base = reactApplicationContext.getExternalFilesDir(null) ?: reactApplicationContext.filesDir
    return File(base, "events").listFiles()?.maxByOrNull { it.lastModified() }?.name ?: ""
  }

  private fun eventDir(): File {
    val base = reactApplicationContext.getExternalFilesDir(null) ?: reactApplicationContext.filesDir
    return File(base, "events/${currentEventId()}")
  }

  private fun uiCullSession(strictness: String = "M"): JSONObject {
    val raw = runCatching { JSONObject(Engine.cullSession()) }.getOrElse { JSONObject().put("images", JSONArray()) }
    val imagesIn = raw.optJSONArray("images") ?: JSONArray()
    val state = runCatching { Engine.eventState(currentEventId()) }.getOrNull()
    val photos = state?.optJSONArray("photos") ?: JSONArray()
    val byId = HashMap<String, JSONObject>()
    for (i in 0 until photos.length()) {
      val photo = photos.getJSONObject(i)
      byId[photo.getString("id")] = photo
    }
    val images = JSONArray()
    if (photos.length() > 0) {
      for (i in 0 until photos.length()) {
        val photo = photos.getJSONObject(i)
        if (photo.optString("cullState") != "done" && !photo.has("starRating")) continue
        images.put(uiImageRow(photo))
      }
    }
    if (images.length() == 0) {
      for (i in 0 until imagesIn.length()) {
        val row = imagesIn.getJSONObject(i)
        val id = row.optString("id").ifEmpty { row.optString("imageId") }
        images.put(uiImageRow(byId[id], row))
      }
    }
    val status = if (images.length() == 0) "idle" else "done"
    return JSONObject()
      .put("sessionId", currentEventId())
      .put("status", status)
      .put("percent", if (status == "done") 100 else 0)
      .put("processed", images.length())
      .put("total", images.length())
      .put("strictness", strictness)
      .put("images", images)
      .put("roles", raw.optJSONObject("roles") ?: JSONObject())
  }

  private fun uiImageRow(photo: JSONObject?, sessionRow: JSONObject? = null): JSONObject {
    val id = photo?.optString("id")?.ifEmpty { null }
      ?: sessionRow?.optString("id")?.ifEmpty { null }
      ?: sessionRow?.optString("imageId")
      ?: ""
    return JSONObject()
      .put("photoId", id)
      .put("id", id)
      .put("imageId", id)
      .put("starRating", photo?.optInt("starRating") ?: sessionRow?.optInt("starRating") ?: 0)
      .put("bucket", photo?.optString("bucket")?.ifEmpty { null } ?: sessionRow?.optString("bucket") ?: "maybe")
      .put("cullRole", photo?.optString("cullRole")?.ifEmpty { null } ?: sessionRow?.optString("cullRole") ?: "Review")
      .put("isBurstWinner", photo?.optBoolean("isBurstWinner") ?: sessionRow?.optBoolean("isBurstWinner") ?: true)
      .put("burstId", photo?.optString("burstId") ?: sessionRow?.optString("burstId") ?: "")
      .put("burstSize", photo?.optInt("burstSize") ?: sessionRow?.optInt("burstSize") ?: 1)
      .put("reason", photo?.optString("reason") ?: sessionRow?.optString("reason") ?: "")
      .put("flags", photo?.optJSONArray("flags") ?: sessionRow?.optJSONArray("flags") ?: JSONArray())
      .put("thumbPath", photo?.optString("thumbPath") ?: photo?.optString("jpegPath") ?: "")
      .put("editPath", photo?.optString("editPath") ?: "")
  }

  companion object {
    const val NAME = "C3Engine"
    const val VERSION = "0.5.0"
  }
}
