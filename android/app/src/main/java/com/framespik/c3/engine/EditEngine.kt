package com.framespik.c3.engine

import android.util.Log
import com.framespik.c3.fpk.FpkNative
import org.json.JSONArray
import org.json.JSONObject
import java.io.File
import java.util.Collections
import java.util.IdentityHashMap
import java.util.Locale
import java.util.concurrent.CompletableFuture
import java.util.concurrent.ExecutionException
import java.util.concurrent.Executors
import java.util.concurrent.atomic.AtomicBoolean

/**
 * Phone edit queue for desktop v5.0.3.
 *
 * One worker, like cull. Each photo keeps the latest panel that has not started.
 * Auto is one event: [FpkNative.editAuto] for the whole list, then each photo's
 * render and sidecar in `auto_event.py` order (capture time, then file name).
 *
 * The integrator adds the call in `Engine.kt`. This file does not edit `Engine.kt`.
 * `EditDataFiles` still checks SHA-256 before [FpkNative.setEditData].
 */
object EditEngine {
  private const val TAG = "C3Edit"
  private const val MEMORY_FILE = "auto-event.json"
  private const val CAMERA_START = "camera"

  /** `open_image.py` RAW_EXTS. A raw memory row counts only when `start` is `camera`. */
  private val RAW_EXTS = setOf(
    ".cr2", ".cr3", ".crw", ".nef", ".nrw", ".arw", ".srf", ".sr2", ".dng", ".raf", ".rw2", ".rwl",
    ".orf", ".pef", ".raw", ".srw", ".3fr", ".fff", ".iiq", ".erf", ".mos", ".mrw", ".x3f", ".kdc",
  )

  private val slotLock = Any()
  private val dataLock = Any()
  private val slots = HashMap<String, Slot>()
  private val onEditThread = ThreadLocal<Boolean>()
  private val stopAuto = AtomicBoolean(false)

  private val worker = Executors.newSingleThreadExecutor { loop ->
    Thread({
      onEditThread.set(true)
      loop.run()
    }, "fpk-edit")
  }

  /**
   * The open event. [stillCurrent] is false once [Engine] has switched events.
   * [emit] is `Engine.emit`: it adds `type` and `eventId`.
   */
  class EditHost(
    val photoStore: PhotoStore,
    val eventId: String,
    val baseDir: File,
    val emit: (type: String, payload: JSONObject) -> Unit,
    val stillCurrent: () -> Boolean = { true },
  )

  private class Slot {
    var panel: String = ""
    var maxEdge: Int = 0
    var wantRender: Boolean = false
    var wantSidecar: Boolean = false
    var host: EditHost? = null
    var ticket: Long = 0
    val waiters = ArrayList<CompletableFuture<JSONObject>>()
  }

  private class StaleEdit : RuntimeException()

  /**
   * SHA-256 stays in [EditDataFiles.file]. A mismatch throws and [FpkNative.setEditData] is not called.
   */
  fun ensureEditData(baseDir: File): String = synchronized(dataLock) {
    val dest = EditDataFiles(File(baseDir, "fpk-edit")).file()
    FpkNative.setEditData(dest.absolutePath)
    dest.absolutePath
  }

  /** Slider or preset. Writes `edits/<id>.jpg`, `analysis/<id>.edit.json`, and `analysis/<id>.xmp`. */
  fun editRender(host: EditHost, photoId: String, panelJson: String, maxEdge: Int): JSONObject {
    if (onEditThread.get() == true) return writeEdit(host, photoId, sourcePath(host, photoId), panelJson, maxEdge, render = true, sidecar = true) { true }
    return enqueue(host, photoId, panelJson, maxEdge, render = true, sidecar = true)
  }

  /** Sidecar only. The same photo's queued render still runs, with this panel. */
  fun editSidecar(host: EditHost, photoId: String, panelJson: String): JSONObject {
    if (onEditThread.get() == true) return writeEdit(host, photoId, sourcePath(host, photoId), panelJson, 0, render = false, sidecar = true) { true }
    return enqueue(host, photoId, panelJson, 0, render = false, sidecar = true)
  }

  /**
   * One event. [paths] is desktop `sources` (the caller's order). [eventDir] is the directory
   * passed to [FpkNative.editAuto], where `auto-event.json` is written.
   * [maxEdge] 0 keeps the opened size. The preview screen uses 2048.
   */
  fun editAuto(host: EditHost, paths: List<String>, eventDir: String, optionsJson: String, maxEdge: Int): JSONObject {
    return submit {
      val options = JSONObject(optionsJson)
      if (paths.isEmpty()) throw IllegalArgumentException("No photos to edit.")
      if (stopAuto.getAndSet(false)) {
        return@submit cancelled(host, options, paths.size, 0, 0, 0, 0, 0, JSONObject(), JSONArray())
      }
      val text = try {
        ensureEditData(host.baseDir)
        emitProgress(host, "reading", "running", "", "", 0, paths.size, 0, 0, 0, 0)
        FpkNative.editAuto(paths.toTypedArray(), eventDir, optionsJson)
      } catch (e: Exception) {
        emitError(host, "reading", paths.size, e)
        throw e
      }
      if (stopAuto.get() || !host.stillCurrent()) {
        return@submit cancelled(host, options, paths.size, 0, 0, 0, 0, 0, JSONObject(), JSONArray())
      }
      val memory = loadMemory(File(eventDir))
      val ordered = desktopOrder(paths, memory)
      val panels = indexPanels(JSONArray(text))
      val previews = JSONObject()
      val order = JSONArray()
      var edited = 0
      var kept = 0
      var failed = 0
      var missing = 0
      var processed = 0
      for ((index, path) in ordered.withIndex()) {
        if (stopAuto.get() || !host.stillCurrent()) {
          return@submit cancelled(host, options, paths.size, index, processed, edited, kept, failed, previews, order, missing)
        }
        val name = File(path).name
        val photoId = photoIdFor(host.photoStore, path)
        order.put(photoId ?: path)
        val row = panels.byPath[path] ?: panels.byAbsolute[File(path).absolutePath]
        if (row != null) panels.used.add(row)
        if (photoId != null && handEdited(host.photoStore, photoId)) {
          kept += 1
          val existing = host.photoStore.get(photoId)?.optString("editPath").orEmpty()
          emitProgress(host, "editing", "running", photoId, existing, index + 1, paths.size, processed, edited, kept, failed, name)
          continue
        }
        val panel = if (row == null) null else panelFor(row)
        if (photoId == null || panel == null) {
          missing += 1
          Log.w(TAG, "edit auto left $name unwritten (photoId=${photoId != null}, panel=${panel != null})")
          emitProgress(host, "editing", "running", photoId ?: "", "", index + 1, paths.size, processed, edited, kept, failed, name)
          continue
        }
        try {
          val panelJson = panel.toString()
          val info = writeEdit(host, photoId, path, panelJson, maxEdge, render = true, sidecar = true) {
            !stopAuto.get() && host.stillCurrent()
          }
          if (info.has("error")) {
            failed += 1
          } else {
            edited += 1
            processed += 1
            val preview = info.optString("previewPath")
            if (preview.isNotEmpty()) previews.put(photoId, preview)
          }
          emitProgress(
            host, "editing", "running", photoId, info.optString("previewPath"),
            index + 1, paths.size, processed, edited, kept, failed, name,
          )
        } catch (e: StaleEdit) {
          return@submit cancelled(host, options, paths.size, index, processed, edited, kept, failed, previews, order, missing)
        } catch (e: Exception) {
          failed += 1
          Log.w(TAG, "edit auto failed for $photoId", e)
          emitProgress(host, "editing", "running", photoId, "", index + 1, paths.size, processed, edited, kept, failed, name)
        }
      }
      val unmatched = panels.rows - panels.used.size
      val payload = donePayload(options, "done", paths.size, processed, edited, kept, failed, previews)
        .put("order", order)
        .put("unmatched", unmatched)
        .put("missing", missing)
      host.emit("edit", JSONObject(payload.toString()))
      payload
    }
  }

  /** Stops the render loop of the current Auto. The native `editAuto` call itself keeps running. */
  fun cancel() {
    stopAuto.set(true)
  }

  /**
   * `auto_event.py:174`:
   * `sorted(sources, key=lambda item: ((memory.get(item.name) or {}).get('t') or float('inf'), item.name))`.
   * Equal keys keep [paths] order.
   */
  fun desktopOrder(paths: List<String>, memory: JSONObject): List<String> {
    return paths.withIndex()
      .sortedWith(compareBy<IndexedValue<String>>({ stampOf(memory, File(it.value).name) }, { File(it.value).name }))
      .map { it.value }
  }

  private fun enqueue(host: EditHost, photoId: String, panelJson: String, maxEdge: Int, render: Boolean, sidecar: Boolean): JSONObject {
    val future = CompletableFuture<JSONObject>()
    var start = false
    synchronized(slotLock) {
      val existing = slots[photoId]
      val slot = existing ?: Slot().also {
        slots[photoId] = it
        start = true
      }
      slot.panel = panelJson
      slot.host = host
      slot.ticket += 1
      if (render) {
        slot.wantRender = true
        slot.wantSidecar = true
        slot.maxEdge = maxEdge
      }
      if (sidecar) slot.wantSidecar = true
      slot.waiters.add(future)
    }
    if (start) worker.execute { drain(photoId) }
    return await(future)
  }

  private fun drain(photoId: String) {
    try {
      while (true) {
        val snap = synchronized(slotLock) {
          val slot = slots[photoId] ?: return
          val host = slot.host ?: return
          Snap(slot.panel, slot.maxEdge, slot.wantRender, slot.wantSidecar, host, photoId, slot.ticket)
        }
        val latest = { synchronized(slotLock) { slots[photoId]?.ticket == snap.ticket } }
        if (!latest()) continue
        val outcome = try {
          if (!snap.host.stillCurrent()) {
            Outcome.Done(JSONObject().put("error", "event changed").put("photoId", photoId))
          } else {
            Outcome.Done(writeEdit(snap.host, photoId, sourcePath(snap.host, photoId), snap.panel, snap.maxEdge, snap.wantRender, snap.wantSidecar, latest))
          }
        } catch (e: StaleEdit) {
          Outcome.Again
        } catch (e: Exception) {
          Outcome.Failed(e)
        }
        when (outcome) {
          Outcome.Again -> continue
          is Outcome.Failed -> {
            val waiters = synchronized(slotLock) {
              val slot = slots[photoId]
              if (slot == null || slot.ticket != snap.ticket) {
                null
              } else {
                val copy = ArrayList(slot.waiters)
                slots.remove(photoId)
                copy
              }
            }
            if (waiters == null) continue
            waiters.forEach { it.completeExceptionally(outcome.error) }
            return
          }
          is Outcome.Done -> {
            val waiters = synchronized(slotLock) {
              val slot = slots[photoId]
              if (slot == null || slot.ticket != snap.ticket) {
                null
              } else {
                val copy = ArrayList(slot.waiters)
                slots.remove(photoId)
                copy
              }
            }
            if (waiters == null) continue
            val body = outcome.result.toString()
            waiters.forEach { it.complete(JSONObject(body)) }
            return
          }
        }
      }
    } catch (t: Throwable) {
      val waiters = synchronized(slotLock) {
        val slot = slots.remove(photoId) ?: return
        ArrayList(slot.waiters)
      }
      waiters.forEach { if (!it.isDone) it.completeExceptionally(t) }
    }
  }

  private fun writeEdit(
    host: EditHost,
    photoId: String,
    path: String,
    panelJson: String,
    maxEdge: Int,
    render: Boolean,
    sidecar: Boolean,
    stillLatest: () -> Boolean,
  ): JSONObject {
    if (!stillLatest()) throw StaleEdit()
    if (photoId.isEmpty() || path.isEmpty()) return JSONObject().put("error", "no file").put("photoId", photoId)
    ensureEditData(host.baseDir)
    val analysis = File(host.photoStore.eventDir, "analysis").apply { mkdirs() }
    val result = JSONObject().put("photoId", photoId)
    if (render) {
      val editFile = File(File(host.photoStore.eventDir, "edits").apply { mkdirs() }, "$photoId.jpg")
      val info = JSONObject(FpkNative.editRender(path, panelJson, editFile.absolutePath, maxEdge))
      File(analysis, "$photoId.edit.json").writeText(panelJson, Charsets.UTF_8)
      val xmp = FpkNative.editSidecar(path, panelJson)
      File(analysis, "$photoId.xmp").writeText(xmp, Charsets.UTF_8)
      val fields = JSONObject().put("editPath", editFile.absolutePath).put("editSource", info.optString("source"))
      host.photoStore.update(photoId, fields)?.let { updated ->
        host.emit("photo", JSONObject().put("photo", updated))
      }
      val keys = info.keys()
      while (keys.hasNext()) {
        val key = keys.next()
        result.put(key, info.get(key))
      }
      result.put("previewPath", editFile.absolutePath)
      return result
    }
    if (sidecar) {
      val xmp = FpkNative.editSidecar(path, panelJson)
      File(analysis, "$photoId.edit.json").writeText(panelJson, Charsets.UTF_8)
      val xmpFile = File(analysis, "$photoId.xmp")
      xmpFile.writeText(xmp, Charsets.UTF_8)
      result.put("xmpPath", xmpFile.absolutePath)
    }
    return result
  }

  private fun sourcePath(host: EditHost, photoId: String): String {
    val photo = host.photoStore.get(photoId) ?: return ""
    return photo.optString("jpegPath").ifEmpty { photo.optString("rawPath") }
  }

  /**
   * `auto_event.py:199`. `values` wins over the three defaults. `preset` and `autoScene` are last.
   * `scene` missing, null, "", or 0 becomes `general`.
   */
  private fun panelFor(row: JSONObject): JSONObject? {
    val values = row.optJSONObject("values")
    if (values != null) {
      val scene = if (row.has("scene") && !row.isNull("scene")) row.get("scene") else null
      return wrapAuto(values, scene)
    }
    return row.optJSONObject("edit")
  }

  private fun wrapAuto(values: JSONObject, scene: Any?): JSONObject {
    val edit = JSONObject()
    edit.put("strength", 100)
    edit.put("whiteBalance", "asShot")
    edit.put("profile", "color")
    val keys = values.keys()
    while (keys.hasNext()) {
      val key = keys.next()
      edit.put(key, values.get(key))
    }
    edit.put("preset", "")
    val autoScene: Any = if (pyTruthy(scene) && scene != null) scene else "general"
    edit.put("autoScene", autoScene)
    return edit
  }

  /** `auto_event.py:67`. A saved panel with no truthy `autoScene` is the photographer's edit. */
  private fun handEdited(store: PhotoStore, photoId: String): Boolean {
    val file = File(File(store.eventDir, "analysis"), "$photoId.edit.json")
    if (!file.isFile) return false
    val parsed = try {
      JSONObject(file.readText(Charsets.UTF_8))
    } catch (e: Exception) {
      return false
    }
    if (parsed.length() == 0) return false
    val scene = if (parsed.has("autoScene") && !parsed.isNull("autoScene")) parsed.get("autoScene") else null
    return !pyTruthy(scene)
  }

  /** `event_memory.py:54` `load`, file `auto-event.json`. */
  private fun loadMemory(eventDir: File): JSONObject {
    val file = File(eventDir, MEMORY_FILE)
    if (!file.isFile) return JSONObject()
    val parsed = try {
      JSONObject(file.readText(Charsets.UTF_8))
    } catch (e: Exception) {
      return JSONObject()
    }
    val kept = JSONObject()
    val keys = parsed.keys()
    while (keys.hasNext()) {
      val name = keys.next()
      val row = parsed.opt(name)
      if (name.startsWith("_")) {
        kept.put(name, row)
        continue
      }
      if (row is JSONObject && currentMemoryRow(name, row)) kept.put(name, row)
    }
    return kept
  }

  /** `event_memory.py:42` `_current`. */
  private fun currentMemoryRow(name: String, row: JSONObject): Boolean {
    val suffix = suffixOf(name)
    if (suffix !in RAW_EXTS) return true
    return row.optString("start") == CAMERA_START
  }

  /**
   * `(row.get('t') or inf)`. `0` and `-0.0` are inf. Missing, null, and non-numbers are inf.
   * NaN stays NaN (`bool(nan)` is true in Python).
   */
  private fun stampOf(memory: JSONObject, fileName: String): Double {
    val row = memory.optJSONObject(fileName) ?: return Double.POSITIVE_INFINITY
    if (!row.has("t") || row.isNull("t")) return Double.POSITIVE_INFINITY
    val t = row.get("t")
    if (t !is Number || !pyTruthy(t)) return Double.POSITIVE_INFINITY
    return t.toDouble()
  }

  private fun pyTruthy(value: Any?): Boolean {
    if (value == null || value == JSONObject.NULL) return false
    return when (value) {
      is Boolean -> value
      is Number -> value.toDouble() != 0.0
      is String -> value.isNotEmpty()
      is JSONObject -> value.length() > 0
      is JSONArray -> value.length() > 0
      else -> true
    }
  }

  private fun suffixOf(name: String): String {
    val dot = name.lastIndexOf('.')
    if (dot < 0) return ""
    return name.substring(dot).lowercase(Locale.ROOT)
  }

  private fun photoIdFor(store: PhotoStore, path: String): String? {
    val absolute = File(path).absolutePath
    val photos = store.all()
    for (i in 0 until photos.length()) {
      val photo = photos.getJSONObject(i)
      if (sameFile(photo.optString("jpegPath"), path, absolute) || sameFile(photo.optString("rawPath"), path, absolute)) {
        val id = photo.optString("id")
        if (id.isNotEmpty()) return id
      }
    }
    return null
  }

  private fun sameFile(stored: String, path: String, absolute: String): Boolean {
    if (stored.isEmpty()) return false
    if (stored == path) return true
    return File(stored).absolutePath == absolute
  }

  private class PanelIndex(
    val byPath: HashMap<String, JSONObject>,
    val byAbsolute: HashMap<String, JSONObject>,
    val used: MutableSet<JSONObject>,
    val rows: Int,
  )

  private fun indexPanels(array: JSONArray): PanelIndex {
    val byPath = HashMap<String, JSONObject>()
    val byAbsolute = HashMap<String, JSONObject>()
    for (i in 0 until array.length()) {
      val row = array.optJSONObject(i) ?: continue
      val path = row.optString("path")
      if (path.isEmpty()) continue
      byPath[path] = row
      byAbsolute[File(path).absolutePath] = row
    }
    val used = Collections.newSetFromMap(IdentityHashMap<JSONObject, Boolean>())
    return PanelIndex(byPath, byAbsolute, used, array.length())
  }

  private fun emitProgress(
    host: EditHost,
    stage: String,
    status: String,
    photoId: String,
    previewPath: String,
    done: Int,
    total: Int,
    processed: Int,
    edited: Int,
    kept: Int,
    failed: Int,
    current: String = "",
  ) {
    val payload = JSONObject()
      .put("status", status)
      .put("stage", stage)
      .put("percent", if (total == 0) 0 else (done * 100) / total)
      .put("processed", processed)
      .put("total", total)
      .put("edited", edited)
      .put("kept", kept)
      .put("failed", failed)
    if (photoId.isNotEmpty()) payload.put("photoId", photoId)
    if (previewPath.isNotEmpty()) payload.put("previewPath", previewPath)
    if (current.isNotEmpty()) payload.put("current", current)
    host.emit("edit", payload)
  }

  private fun emitError(host: EditHost, stage: String, total: Int, error: Exception) {
    host.emit(
      "edit",
      JSONObject()
        .put("status", "error")
        .put("stage", stage)
        .put("reason", error.message ?: "edit failed")
        .put("percent", 0)
        .put("processed", 0)
        .put("total", total)
        .put("edited", 0)
        .put("kept", 0)
        .put("failed", 0),
    )
  }

  private fun donePayload(
    options: JSONObject,
    status: String,
    total: Int,
    processed: Int,
    edited: Int,
    kept: Int,
    failed: Int,
    previews: JSONObject,
  ): JSONObject {
    return JSONObject()
      .put("status", status)
      .put("stage", "editing")
      .put("strength", options.optString("strength", "M"))
      .put("scope", options.optString("scope", "keepers"))
      .put("percent", if (status == "done") 100 else if (total == 0) 0 else (processed * 100) / total)
      .put("processed", processed)
      .put("total", total)
      .put("edited", edited)
      .put("kept", kept)
      .put("failed", failed)
      .put("previews", JSONObject(previews.toString()))
  }

  private fun cancelled(
    host: EditHost,
    options: JSONObject,
    total: Int,
    done: Int,
    processed: Int,
    edited: Int,
    kept: Int,
    failed: Int,
    previews: JSONObject,
    order: JSONArray,
    missing: Int = 0,
  ): JSONObject {
    val payload = donePayload(options, "cancelled", total, processed, edited, kept, failed, previews)
      .put("percent", if (total == 0) 0 else (done * 100) / total)
      .put("order", order)
      .put("missing", missing)
    host.emit("edit", JSONObject(payload.toString()))
    return payload
  }

  private data class Snap(
    val panel: String,
    val maxEdge: Int,
    val wantRender: Boolean,
    val wantSidecar: Boolean,
    val host: EditHost,
    val photoId: String,
    val ticket: Long,
  )

  private sealed class Outcome {
    class Done(val result: JSONObject) : Outcome()
    class Failed(val error: Exception) : Outcome()
    object Again : Outcome()
  }

  private fun submit(block: () -> JSONObject): JSONObject {
    if (onEditThread.get() == true) return block()
    return await(CompletableFuture.supplyAsync(block, worker))
  }

  private fun await(future: CompletableFuture<JSONObject>): JSONObject {
    try {
      return future.get()
    } catch (e: ExecutionException) {
      val cause = e.cause
      if (cause is RuntimeException) throw cause
      if (cause is Error) throw cause
      throw IllegalStateException(cause?.message ?: "edit failed", cause)
    } catch (e: InterruptedException) {
      Thread.currentThread().interrupt()
      throw IllegalStateException("edit interrupted", e)
    }
  }
}
