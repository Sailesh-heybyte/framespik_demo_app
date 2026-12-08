package com.framespik.c3.engine

import android.app.Activity
import android.content.ActivityNotFoundException
import android.content.ComponentName
import android.content.Intent
import android.os.Build
import android.os.StatFs
import android.provider.Settings
import com.facebook.react.bridge.ActivityEventListener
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
class C3EngineModule(reactContext: ReactApplicationContext) : NativeC3EngineSpec(reactContext), ActivityEventListener {

  private val cullJobs = Executors.newSingleThreadExecutor()
  private var importPromise: Promise? = null

  init {
    Engine.init(reactContext)
    Engine.emitter = { json -> emitOnEngineEvent(json) }
    reactContext.addActivityEventListener(this)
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

  /** Options: the Cull screen's plan (desktop DEFAULT_PLAN shape, levels already strict / moderate / lenient). */
  override fun startCull(optionsJson: String, promise: Promise) {
    cullJobs.execute {
      try {
        Engine.runJudge(JSONObject(optionsJson))
        val session = Engine.cullScreen()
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
      promise.resolve(Engine.cullScreen().toString())
    } catch (e: Exception) {
      promise.reject("cull_session_failed", e.message ?: "Could not read cull session", e)
    }
  }

  /** [photoId] is the row's imageId (one per file, as on the desktop). Decision: { flag?, stars?, bucketOverride? }. */
  override fun setCullDecision(photoId: String, decisionJson: String, promise: Promise) {
    try {
      Engine.setCullDecision(photoId, JSONObject(decisionJson))
      promise.resolve(Engine.cullScreen().toString())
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
        val asked = options.optJSONArray("paths")
        val state = Engine.eventState(currentEventId())
        val photos = state.optJSONArray("photos") ?: JSONArray()
        val paths = ArrayList<String>()
        val idForPath = HashMap<String, String>()
        for (i in 0 until photos.length()) {
          val photo = photos.getJSONObject(i)
          val source = photo.optString("jpegPath").ifEmpty { photo.optString("rawPath") }
          if (source.isEmpty()) continue
          idForPath[source] = photo.getString("id")
          val wanted = asked == null || (0 until asked.length()).any { asked.getString(it) == source }
          if (wanted) paths.add(source)
        }
        Engine.ensureEditData()
        val panels = JSONArray(FpkNative.editAuto(paths.toTypedArray(), eventDir().absolutePath, optionsJson))
        val previews = JSONObject()
        var processed = 0
        for (i in 0 until panels.length()) {
          val row = panels.getJSONObject(i)
          val path = row.optString("path")
          val id = idForPath[path] ?: continue
          val panel = row.optJSONObject("values") ?: JSONObject()
          if (!panel.has("strength")) panel.put("strength", 100)
          val info = Engine.renderCurrent(id, panel.toString(), 2048)
          val preview = info.optString("previewPath")
          if (preview.isNotEmpty()) {
            previews.put(id, preview)
            processed += 1
          }
          emitOnEngineEvent(
            JSONObject()
              .put("type", "edit")
              .put("eventId", currentEventId())
              .put("photoId", id)
              .put("previewPath", preview)
              .put("percent", ((i + 1) * 100) / panels.length().coerceAtLeast(1))
              .put("processed", processed)
              .put("total", panels.length())
              .put("status", "running")
              .toString(),
          )
        }
        val payload = JSONObject()
          .put("status", "done")
          .put("strength", strength)
          .put("scope", scope)
          .put("percent", 100)
          .put("processed", processed)
          .put("total", paths.size)
          .put("previews", previews)
        emitOnEngineEvent(JSONObject(payload.toString()).put("type", "edit").put("eventId", currentEventId()).toString())
        promise.resolve(payload.toString())
      } catch (e: Exception) {
        promise.reject("edit_failed", e.message ?: "Auto edit failed", e)
      }
    }
  }

  override fun listEditPresets(promise: Promise) {
    cullJobs.execute {
      try {
        Engine.ensureEditData()
        promise.resolve(FpkNative.editPresets())
      } catch (e: Exception) {
        promise.reject("presets_failed", e.message ?: "Could not read presets", e)
      }
    }
  }

  override fun importEditPreset(promise: Promise) {
    val activity = reactApplicationContext.currentActivity
    if (activity == null) {
      promise.reject("import_failed", "Open the app to import a preset")
      return
    }
    importPromise = promise
    val intent = Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("*/*")
    try {
      activity.startActivityForResult(intent, IMPORT_PRESET)
    } catch (e: ActivityNotFoundException) {
      importPromise = null
      promise.reject("import_failed", "No file picker on this phone", e)
    }
  }

  override fun onActivityResult(activity: Activity, requestCode: Int, resultCode: Int, data: Intent?) {
    if (requestCode != IMPORT_PRESET) return
    val promise = importPromise
    importPromise = null
    if (promise == null) return
    val uri = data?.data
    if (resultCode != Activity.RESULT_OK || uri == null) {
      promise.reject("import_cancelled", "Import cancelled")
      return
    }
    cullJobs.execute {
      try {
        val name = uri.lastPathSegment?.substringAfterLast('/') ?: "preset.xmp"
        val dest = File(reactApplicationContext.cacheDir, name.substringAfterLast(':'))
        reactApplicationContext.contentResolver.openInputStream(uri).use { input ->
          if (input == null) throw java.io.IOException("empty preset")
          dest.outputStream().use { input.copyTo(it) }
        }
        Engine.ensureEditData()
        promise.resolve(FpkNative.editImportPreset(dest.absolutePath))
      } catch (e: Exception) {
        promise.reject("import_failed", e.message ?: "Could not import preset", e)
      }
    }
  }

  override fun onNewIntent(intent: Intent) {}

  override fun setEditPanel(photoId: String, panelJson: String, promise: Promise) {
    cullJobs.execute {
      try {
        promise.resolve(Engine.renderCurrent(photoId, panelJson, 2048).toString())
      } catch (e: Exception) {
        promise.reject("edit_failed", e.message ?: "Could not render", e)
      }
    }
  }

  override fun setCullResults(json: String, promise: Promise) {
    try {
      Engine.setCullResults(json)
      promise.resolve(null)
    } catch (e: Exception) {
      promise.reject("cull_results_failed", e.message ?: "Could not save cull results", e)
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

  companion object {
    const val NAME = "C3Engine"
    const val VERSION = "0.5.0"
    const val IMPORT_PRESET = 44045
  }
}
