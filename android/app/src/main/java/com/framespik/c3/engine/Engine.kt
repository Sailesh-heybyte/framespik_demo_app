package com.framespik.c3.engine

import android.content.Context
import android.util.Log
import com.framespik.c3.fpk.FpkNative
import org.json.JSONArray
import org.json.JSONObject
import java.io.File
import java.net.Inet4Address
import java.net.NetworkInterface
import java.security.SecureRandom
import java.util.Locale
import java.util.concurrent.ConcurrentHashMap
import java.util.concurrent.Executors

/**
 * The photo engine. Lives as long as the app process; the foreground service keeps it alive
 * while receiving. Screens see it only through C3EngineModule (events + a few calls).
 *
 *   camera ──FTP──▶ PhotoStore (files, previews) ──▶ face scan queue ──▶ faces/<photo>.json + People
 *                                                         └──▶ upload (one button) ──▶ cloud
 */
object Engine : FtpListener {
  private const val TAG = "C3Engine"
  const val FTP_PORT = 2121
  val CAMERA_USERS = listOf("cam1", "cam2", "cam3", "cam4", "cam5")
  private const val PREFS = "c3.engine"
  private const val RECEIVING_EVENT_MS = 250L
  private const val MODEL_EVENT_MS = 300L
  private const val UPLOAD_EVENT_MS = 250L
  private const val RECEIVE_THREADS = 3
  private const val SCAN_WAIT_MS = 1500L
  private const val CULL_VERSION = "fpkengine-5.0.3"

  /** Set by the React Native module; every engine event goes out through it as JSON. */
  @Volatile var emitter: ((String) -> Unit)? = null

  private lateinit var appContext: Context
  private var server: FtpServer? = null
  @Volatile private var store: PhotoStore? = null
  @Volatile private var people: People? = null
  @Volatile private var eventId: String = ""
  private var eventName: String = ""

  // Previews and the index: one at a time, off the FTP threads.
  // Received files are filed (thumbnail, index) on a few threads: 4–5 cameras send at once.
  private val worker = Executors.newFixedThreadPool(RECEIVE_THREADS)
  // Face scans: one photo at a time (each scan already uses 4 cores).
  // Several photos are face-scanned at once (see FaceScanner.SCAN_THREADS).
  private val scanWorker = Executors.newFixedThreadPool(FaceScanner.SCAN_THREADS)
  // Cull and the sensor develop: one photo at a time. A RAW develop is heavy, and the judge
  // must see a finished analysis file.
  private val cullWorker = Executors.newSingleThreadExecutor()
  private val judgeLock = Any()
  private val modelLock = Any()
  private val queued = ConcurrentHashMap.newKeySet<String>()
  private val cameras = ConcurrentHashMap<String, JSONObject>()
  private val lastReceivingEvent = ConcurrentHashMap<String, Long>()

  private val modelFiles by lazy { ModelFiles(File(baseDir(), "models")) }
  private val scanner by lazy { FaceScanner(modelFiles) }
  @Volatile private var modelState = "unknown" // unknown | missing | downloading | ready | failed
  @Volatile private var modelError = ""
  @Volatile private var lastModelEvent = 0L

  // Upload: one event at a time, on its own thread.
  private val uploadWorker = Executors.newSingleThreadExecutor()
  @Volatile private var uploader: Uploader? = null
  @Volatile var isUploading = false
    private set
  @Volatile private var upload = JSONObject().put("state", "idle")
  @Volatile private var uploadEventId = ""
  @Volatile private var sentBytes = 0L
  @Volatile private var lastUploadEvent = 0L

  fun init(context: Context) {
    if (!::appContext.isInitialized) appContext = context.applicationContext
  }

  val isReceiving: Boolean
    get() = server?.isRunning == true

  /** Receiving or uploading: the foreground service stays while either runs. */
  val isBusy: Boolean
    get() = isReceiving || isUploading

  /** The notification line while busy. */
  fun serviceText(): Pair<String, String> {
    val photos = store?.count() ?: 0
    if (isUploading) {
      val done = upload.optInt("photosDone")
      val total = upload.optInt("photosTotal")
      return "Framespik C³ is uploading" to "$done of $total photos in the cloud"
    }
    val cameraText = if (cameras.size == 1) "1 camera" else "${cameras.size} cameras"
    return "Framespik C³ is receiving" to "$photos photos · $cameraText connected"
  }

  // ---------- events ----------

  /** Opens an event's photos (also without receiving) and scans any photo not scanned yet. */
  @Synchronized
  fun openEvent(id: String, name: String) {
    if (store == null || id != eventId) {
      if (isReceiving) stopReceiving()
      if (isUploading) cancelUpload()
      eventId = id
      eventName = name
      val photoStore = PhotoStore(eventDir(id))
      store = photoStore
      people = People(File(photoStore.eventDir, "people.json"))
      queued.clear()
    }
    store?.unscanned()?.forEach { queueScan(it) }
    val open = store
    if (open != null) {
      val photos = open.all()
      for (i in 0 until photos.length()) queueCull(photos.getJSONObject(i).getString("id"))
    }
  }

  fun eventState(id: String): JSONObject {
    val current = store
    val photoStore = if (current != null && id == eventId) current else PhotoStore(eventDir(id))
    val group = if (id == eventId) people else People(File(photoStore.eventDir, "people.json"))
    return JSONObject()
      .put("photos", photoStore.all())
      .put("people", group?.summary() ?: JSONArray())
      .put("models", modelInfo())
  }

  fun faces(photoId: String): JSONObject {
    val file = store?.facesFile(photoId)
    if (file == null || !file.isFile) return JSONObject().put("faces", JSONArray())
    return JSONObject(file.readText())
  }

  // ---------- receiving ----------

  @Synchronized
  fun startReceiving(id: String, name: String): JSONObject {
    if (isReceiving && id == eventId) return receiverInfo()
    openEvent(id, name)
    val photoStore = store!!
    val ftp = FtpServer(
      port = FTP_PORT,
      password = password(),
      rootFor = { user -> if (user in CAMERA_USERS) photoStore.cameraDir(user) else null },
      listener = this,
    )
    ftp.start()
    server = ftp
    emit("receiver", receiverInfo())
    return receiverInfo()
  }

  @Synchronized
  fun stopReceiving() {
    server?.stop()
    server = null
    cameras.clear()
    if (eventId.isNotEmpty()) emit("receiver", receiverInfo())
  }

  fun receiverInfo(): JSONObject = JSONObject().apply {
    put("running", isReceiving)
    put("eventId", eventId)
    put("eventName", eventName)
    put("port", FTP_PORT)
    put("password", password())
    put("users", JSONArray(CAMERA_USERS))
    put("addresses", addresses())
    put("cameras", JSONArray().apply { cameras.values.forEach { put(it) } })
    put("photoCount", store?.count() ?: 0)
  }

  // ---------- FTP callbacks (server threads) ----------

  override fun onLogin(user: String, ip: String) {
    val camera = JSONObject().apply {
      put("user", user)
      put("ip", ip)
      put("connectedAt", System.currentTimeMillis())
    }
    cameras[user] = camera
    emit("camera", JSONObject().put("state", "connected").put("camera", camera))
  }

  override fun onLogout(user: String) {
    cameras.remove(user)
    emit("camera", JSONObject().put("state", "disconnected").put("camera", JSONObject().put("user", user)))
  }

  override fun onReceiving(user: String, fileName: String, bytes: Long) {
    val key = "$user/$fileName"
    val now = System.currentTimeMillis()
    if (now - (lastReceivingEvent[key] ?: 0L) < RECEIVING_EVENT_MS) return
    lastReceivingEvent[key] = now
    emit("receiving", JSONObject().put("camera", user).put("fileName", fileName).put("bytes", bytes))
  }

  override fun onReceived(user: String, file: File) {
    lastReceivingEvent.remove("$user/${file.name}")
    val photoStore = store ?: return
    worker.execute {
      try {
        val photo = photoStore.addFile(user, file)
        emit("photo", JSONObject().put("photo", photo))
        ReceiverService.update(appContext)
        if (PhotoStore.kindOf(file.name) == PhotoStore.KIND_JPEG) queueScan(photo.getString("id"))
        queueImaging(file)
        // Each file is its own frame on the desktop (a RAW+JPEG pair becomes twins), so both are culled.
        queueCull(photo.getString("id"))
      } catch (e: Exception) {
        Log.w(TAG, "could not add ${file.name}", e)
        emit("failed", JSONObject().put("camera", user).put("fileName", file.name).put("reason", e.message ?: ""))
      }
    }
  }

  override fun onFailed(user: String, fileName: String, reason: String) {
    lastReceivingEvent.remove("$user/$fileName")
    emit("failed", JSONObject().put("camera", user).put("fileName", fileName).put("reason", reason))
  }

  // ---------- native imaging (stage 4.1) ----------

  /**
   * The desktop's imaging measurements for a received file (JPEG or RAW), from the C++ engine.
   * Saved as analysis/<file>.imaging.json so it can be checked against the desktop with
   * engine-tests/check_report.py. A failure here never touches the photo or the face scan.
   */
  private fun queueImaging(file: File) {
    val dir = store?.eventDir ?: return
    scanWorker.execute {
      try {
        val report = FpkNative.imagingReport(file.absolutePath)
        val out = File(dir, "analysis").apply { mkdirs() }
        File(out, "${file.name}.imaging.json").writeText(report)
      } catch (e: Throwable) {
        Log.w(TAG, "imaging report failed for ${file.name}", e)
      }
    }
  }

  // ---------- face scan ----------

  private fun queueScan(photoId: String) {
    if (!queued.add(photoId)) return
    val forEvent = eventId
    scanWorker.execute {
      try {
        if (forEvent == eventId) scanOne(photoId)
      } finally {
        queued.remove(photoId)
      }
    }
  }

  /** Models on the phone? Downloads them once (on the scan thread), with progress events. */
  private fun ensureModels(): Boolean = synchronized(modelLock) { ensureModelsLocked() }

  private fun ensureModelsLocked(): Boolean {
    if (modelFiles.isReady()) {
      setModelState("ready", 1.0)
      return true
    }
    if (modelState == "failed") return false
    setModelState("downloading", 0.0)
    return try {
      modelFiles.download { done, total ->
        val now = System.currentTimeMillis()
        if (now - lastModelEvent > MODEL_EVENT_MS) {
          lastModelEvent = now
          setModelState("downloading", if (total > 0) done.toDouble() / total else 0.0)
        }
      }
      setModelState("ready", 1.0)
      true
    } catch (e: Exception) {
      Log.w(TAG, "model download failed", e)
      modelError = e.message ?: "download failed"
      setModelState("failed", 0.0)
      false
    }
  }

  /** Tries the model download again and scans every photo still waiting. */
  fun retryModels() {
    if (modelState == "failed") modelState = "missing"
    store?.unscanned()?.forEach { queueScan(it) }
    val open = store
    if (open != null) {
      val photos = open.all()
      for (i in 0 until photos.length()) queueCull(photos.getJSONObject(i).getString("id"))
    }
  }

  private fun scanOne(photoId: String) {
    val photoStore = store ?: return
    val group = people ?: return
    val photo = photoStore.get(photoId) ?: return
    val jpeg = photo.optString("jpegPath").takeIf { it.isNotEmpty() }?.let { File(it) } ?: return
    if (!ensureModels()) {
      photoStore.update(photoId, JSONObject().put("scanState", "waitingModels"))?.let { emit("photo", JSONObject().put("photo", it)) }
      return
    }
    photoStore.update(photoId, JSONObject().put("scanState", "scanning"))?.let { emit("photo", JSONObject().put("photo", it)) }
    val started = System.currentTimeMillis()
    try {
      val timing = FaceScanner.Timing()
      val result = scanner.scan(jpeg, photoStore.cropsDir, photoId, timing)
      val faces = result.getJSONArray("faces")
      val personIds = JSONArray()
      for (i in 0 until faces.length()) {
        val face = faces.getJSONObject(i)
        val vector = face.getJSONArray("embedding")
        val embedding = FloatArray(vector.length()) { vector.getDouble(it).toFloat() }
        val personId = group.assign(embedding, photoId, face.getString("cropPath"), face.optDouble("qualityScore", 0.0))
        face.put("personId", personId)
        personIds.put(personId)
      }
      group.save()
      result.put("photoId", photoId)
      result.put("clientFileName", jpeg.name)
      photoStore.facesFile(photoId).writeText(result.toString())
      val updated = photoStore.update(
        photoId,
        JSONObject()
          .put("scanState", "done")
          .put("faceCount", faces.length())
          .put("personIds", personIds)
          .put("scanMs", System.currentTimeMillis() - started)
          .put("scanTiming", JSONObject()
            .put("decodeMs", timing.decodeMs)
            .put("detectMs", timing.detectMs)
            .put("embedMs", timing.embedMs)
            .put("landmarkMs", timing.landmarkMs)),
      )
      updated?.let { emit("photo", JSONObject().put("photo", it)) }
      emit("people", JSONObject().put("people", group.summary()))
      queueCull(photoId)
    } catch (e: Throwable) {
      Log.w(TAG, "face scan failed for $photoId", e)
      photoStore.update(photoId, JSONObject().put("scanState", "failed").put("scanError", e.message ?: "scan failed"))
        ?.let { emit("photo", JSONObject().put("photo", it)) }
      queueCull(photoId)
    }
  }

  private fun setModelState(state: String, progress: Double) {
    modelState = state
    emit("models", modelInfo().put("progress", progress))
  }

  private fun modelInfo(): JSONObject {
    if (modelState == "unknown") modelState = if (modelFiles.isReady()) "ready" else "missing"
    return JSONObject().put("state", modelState).put("error", modelError)
  }

  // ---------- cull + edit (stages 4.2–4.5) ----------
  //
  // Culling is the desktop's photoCulling v5.0.3 in C++ (fpkengine), checked against the
  // desktop's own Python: every file is analysed as it arrives (FpkNative.cullAnalyze), and the
  // whole shoot is judged from those saved records (FpkNative.cullSession), as finish_session does.

  private val pendingCulls = java.util.concurrent.atomic.AtomicInteger(0)

  private fun queueCull(photoId: String) {
    val forEvent = eventId
    pendingCulls.incrementAndGet()
    cullWorker.execute {
      try {
        if (forEvent == eventId) cullOne(photoId)
      } finally {
        // Judge once the queue is quiet: a burst of 40 frames is one judge, not 40.
        val quiet = pendingCulls.decrementAndGet() == 0
        if (forEvent == eventId) {
          try {
            if (quiet) {
              runJudge()
              emit("cull", cullScreen())
            } else {
              emit("cull", cullProgress())
            }
          } catch (e: Throwable) {
            Log.w(TAG, "cull session failed", e)
          }
        }
      }
    }
  }

  /** The saved analysis of one received file (JPEG or RAW). */
  private fun frameRecord(photoStore: PhotoStore, path: String): File =
    File(File(photoStore.eventDir, "analysis"), "${File(path).name}.frame")

  /** The photo's files the cull reads: its JPEG and its RAW, each a frame of its own on the desktop. */
  private fun cullFiles(photo: JSONObject): List<String> =
    listOf("jpegPath", "rawPath").map { photo.optString(it) }.filter { it.isNotEmpty() && File(it).isFile }

  /**
   * Analyses each file of one photo that has no record yet, then develops the edit preview.
   * Needs the face models; without them the photo waits and retryModels() queues it again.
   */
  private fun cullOne(photoId: String) {
    val photoStore = store ?: return
    val photo = photoStore.get(photoId) ?: return
    val files = cullFiles(photo)
    if (files.isEmpty()) return
    if (!ensureModels()) return
    File(photoStore.eventDir, "analysis").mkdirs()
    val todo = files.filter { photo.optString("cullVersion") != CULL_VERSION || !frameRecord(photoStore, it).isFile }
    try {
      todo.forEach { path ->
        FpkNative.cullAnalyze(path, modelsDir().absolutePath, frameRecord(photoStore, path).absolutePath)
      }
      if (todo.isNotEmpty()) {
        val fields = JSONObject().put("cullVersion", CULL_VERSION).put("cullState", "measured").put("cullError", "")
        photoStore.update(photoId, fields)?.let { emit("photo", JSONObject().put("photo", it)) }
      }
    } catch (e: Throwable) {
      Log.w(TAG, "cull failed for $photoId", e)
      photoStore.update(photoId, JSONObject().put("cullState", "failed").put("cullError", e.message ?: "cull failed"))
        ?.let { emit("photo", JSONObject().put("photo", it)) }
      return
    }
    developOne(photoStore, photoId)
  }

  /** Arrival does not write an edit. editRender is not the desktop grade yet. */
  private fun developOne(photoStore: PhotoStore, photoId: String) {
  }

  /** The desktop's render for the open event. [maxEdge] 0 is full size. */
  fun renderCurrent(photoId: String, panelJson: String, maxEdge: Int): JSONObject {
    val photoStore = store ?: return JSONObject().put("error", "no event")
    return renderEdit(photoStore, photoId, panelJson, maxEdge)
  }

  /** The desktop's render: JPEG, panel JSON and XMP sidecar. [maxEdge] 0 is full size. */
  fun renderEdit(photoStore: PhotoStore, photoId: String, panelJson: String, maxEdge: Int): JSONObject {
    val photo = photoStore.get(photoId) ?: JSONObject()
    val path = photo.optString("jpegPath").ifEmpty { photo.optString("rawPath") }
    if (path.isEmpty()) return JSONObject().put("error", "no file")
    val analysis = File(photoStore.eventDir, "analysis").apply { mkdirs() }
    val editFile = File(File(photoStore.eventDir, "edits").apply { mkdirs() }, "$photoId.jpg")
    ensureEditData()
    val info = JSONObject(FpkNative.editRender(path, panelJson, editFile.absolutePath, maxEdge))
    File(analysis, "$photoId.edit.json").writeText(panelJson)
    File(analysis, "$photoId.xmp").writeText(FpkNative.editSidecar(path, panelJson))
    val fields = JSONObject().put("editPath", editFile.absolutePath).put("editSource", info.optString("source"))
    photoStore.update(photoId, fields)?.let { emit("photo", JSONObject().put("photo", it)) }
    return info.put("previewPath", editFile.absolutePath)
  }

  /** The measured tables, downloaded or copied into the app folder. Not an APK asset. */
  fun ensureEditData(): String {
    val dest = EditDataFiles(File(baseDir(), "fpk-edit")).file()
    FpkNative.setEditData(dest.absolutePath)
    return dest.absolutePath
  }

  /** What the Cull screen is showing, saved for the upload. */
  fun setCullResults(json: String) {
    val photoStore = store ?: return
    File(photoStore.eventDir, "analysis").mkdirs()
    File(photoStore.eventDir, "analysis/cull-results.json").writeText(json)
  }

  /**
   * The desktop's finish_session over every saved record: bursts, people, stars, buckets.
   * [plan] is the Cull screen's plan (the desktop's DEFAULT_PLAN shape). Its engine part goes to
   * the C++ engine; the rest (Auto Selection, Cull to Target) is applied on screen by the
   * desktop's own rules, so the whole plan is kept beside the session. Null re-runs the last plan.
   */
  fun runJudge(plan: JSONObject? = null) {
    val photoStore = store ?: return
    val analysis = File(photoStore.eventDir, "analysis").apply { mkdirs() }
    val planFile = File(analysis, "cull-plan.json")
    // Before the first cull from the screen, the desktop's DEFAULT_PLAN engine settings.
    val usePlan = plan ?: runCatching { JSONObject(planFile.readText()) }.getOrNull()
      ?: JSONObject().put("duplicates", "moderate").put("blinks", "moderate").put("focus", "moderate")
        .put("detectHighlights", true)
    if (plan != null) planFile.writeText(plan.toString())
    val photos = photoStore.all()
    val records = mutableListOf<String>()
    for (i in 0 until photos.length()) {
      cullFiles(photos.getJSONObject(i)).forEach { path ->
        val record = frameRecord(photoStore, path)
        if (record.isFile) records += record.absolutePath
      }
    }
    if (records.isEmpty()) return
    val options = JSONObject()
    listOf("shootType", "duplicates", "blinks", "focus").forEach { key -> options.put(key, usePlan.optString(key)) }
    listOf("detectDuplicates", "detectEyes", "detectBlur", "detectHighlights").forEach { key ->
      options.put(key, usePlan.optBoolean(key, key != "detectHighlights"))
    }
    val session = synchronized(judgeLock) { JSONObject(FpkNative.cullSession(records.toTypedArray(), options.toString())) }
    File(analysis, "fpk-session.json").writeText(session.toString())
    val byPath = photoIdsByPath(photoStore)
    val images = session.optJSONArray("images") ?: return
    // The photo keeps the engine's own verdict for its canonical file (a RAW twin mirrors its JPEG).
    val rowById = HashMap<String, JSONObject>()
    for (i in 0 until images.length()) {
      val image = images.getJSONObject(i)
      val id = byPath[File(image.optString("path")).absolutePath] ?: continue
      if (!rowById.containsKey(id) || image.optString("twinOf").isEmpty()) rowById[id] = image
    }
    rowById.forEach { (id, image) ->
      val fields = JSONObject().put("cullState", "done").put("cullEngine", "fpkengine")
      listOf(
        "starRating", "cullRole", "bucket", "isBurstWinner", "burstId", "burstSize", "burstIndex",
        "stackKind", "reason", "keepRank", "basicStatus", "basicReason", "qualityScore", "flags", "imageId",
      ).forEach { key -> if (image.has(key)) fields.put(key, image.get(key)) }
      photoStore.update(id, fields)?.let { emit("photo", JSONObject().put("photo", it)) }
    }
  }

  private fun photoIdsByPath(photoStore: PhotoStore): Map<String, String> {
    val map = HashMap<String, String>()
    val photos = photoStore.all()
    for (i in 0 until photos.length()) {
      val photo = photos.getJSONObject(i)
      cullFiles(photo).forEach { map[File(it).absolutePath] = photo.getString("id") }
    }
    return map
  }

  /**
   * What the Cull screen shows: the engine's rows exactly as the desktop gets them (one per file,
   * keyed by imageId), each with its photo, thumbnail and edit; the plan; the photographer's
   * decisions; and how far the per-photo analysis has got.
   */
  fun cullScreen(): JSONObject {
    val photoStore = store ?: return JSONObject().put("status", "idle").put("images", org.json.JSONArray())
    val analysis = File(photoStore.eventDir, "analysis")
    val photos = photoStore.all()
    var total = 0
    var processed = 0
    val photoById = HashMap<String, JSONObject>()
    for (i in 0 until photos.length()) {
      val photo = photos.getJSONObject(i)
      photoById[photo.getString("id")] = photo
      cullFiles(photo).forEach { path ->
        total += 1
        if (photo.optString("cullVersion") == CULL_VERSION && frameRecord(photoStore, path).isFile) processed += 1
      }
    }
    val session = runCatching { JSONObject(File(analysis, "fpk-session.json").readText()) }.getOrNull()
    val byPath = photoIdsByPath(photoStore)
    val images = org.json.JSONArray()
    session?.optJSONArray("images")?.let { rows ->
      for (i in 0 until rows.length()) {
        val row = rows.getJSONObject(i)
        val id = byPath[File(row.optString("path")).absolutePath] ?: continue
        val photo = photoById[id] ?: continue
        row.put("photoId", id)
        row.put("thumbPath", photo.optString("thumbPath").ifEmpty { photo.optString("jpegPath") })
        row.put("editPath", photo.optString("editPath"))
        images.put(row)
      }
    }
    val running = pendingCulls.get() > 0 || processed < total
    val status = when {
      total == 0 -> "idle"
      running -> "running"
      session != null -> "done"
      else -> "idle"
    }
    return JSONObject()
      .put("sessionId", eventId)
      .put("status", status)
      .put("processed", processed)
      .put("total", total)
      .put("percent", if (total > 0) processed * 100 / total else 0)
      .put("plan", runCatching { JSONObject(File(analysis, "cull-plan.json").readText()) }.getOrNull() ?: JSONObject())
      .put("decisions", readDecisions(photoStore))
      .put("summary", session?.let { summaryOf(it) } ?: JSONObject())
      .put("images", images)
  }

  /** How far the per-photo analysis has got, without the rows (sent after every photo). */
  private fun cullProgress(): JSONObject {
    val photoStore = store ?: return JSONObject().put("status", "idle")
    val photos = photoStore.all()
    var total = 0
    var processed = 0
    for (i in 0 until photos.length()) {
      val photo = photos.getJSONObject(i)
      cullFiles(photo).forEach { path ->
        total += 1
        if (photo.optString("cullVersion") == CULL_VERSION && frameRecord(photoStore, path).isFile) processed += 1
      }
    }
    return JSONObject()
      .put("status", if (total == 0) "idle" else "running")
      .put("processed", processed)
      .put("total", total)
      .put("percent", if (total > 0) processed * 100 / total else 0)
  }

  private fun summaryOf(session: JSONObject): JSONObject = JSONObject()
    .put("imageCount", session.optInt("imageCount"))
    .put("stackCount", session.optInt("stackCount"))
    .put("rawTwinCount", session.optInt("rawTwinCount"))
    .put("people", session.optJSONArray("people") ?: org.json.JSONArray())

  private fun decisionsFile(photoStore: PhotoStore) = File(File(photoStore.eventDir, "analysis"), "cull-decisions.json")

  private fun readDecisions(photoStore: PhotoStore): JSONObject =
    runCatching { JSONObject(decisionsFile(photoStore).readText()) }.getOrNull() ?: JSONObject()

  /**
   * The photographer's choice for one file (the desktop's decision: flag "pick", stars 0-5,
   * bucketOverride). An empty decision is removed, as on the desktop.
   */
  @Synchronized
  fun setCullDecision(imageId: String, change: JSONObject): JSONObject {
    val photoStore = store ?: throw IllegalStateException("No event is open")
    val all = readDecisions(photoStore)
    val merged = all.optJSONObject(imageId) ?: JSONObject()
    change.keys().forEach { key -> merged.put(key, change.get(key)) }
    val empty = merged.optString("flag").isEmpty() && merged.optInt("stars", 0) == 0 && !merged.has("bucketOverride")
    if (empty) all.remove(imageId) else all.put(imageId, merged)
    File(photoStore.eventDir, "analysis").mkdirs()
    decisionsFile(photoStore).writeText(all.toString())
    return all
  }

  private fun modelsDir(): File = File(baseDir(), "models").apply { mkdirs() }

  /** Written when a panel has been rendered, so the preview and the upload see the file. */
  fun recordEdit(photoId: String, editPath: String, settings: JSONObject? = null) {
    val fields = JSONObject().put("editPath", editPath)
    settings?.let {
      if (it.has("source")) fields.put("editSource", it.getString("source"))
      if (it.has("temperatureK") && !it.isNull("temperatureK")) fields.put("editTemperatureK", it.get("temperatureK"))
      if (it.has("exposureEv") && !it.isNull("exposureEv")) fields.put("editExposureEv", it.get("exposureEv"))
    }
    store?.update(photoId, fields)?.let { emit("photo", JSONObject().put("photo", it)) }
  }

  fun cullSession(): String {
    val photoStore = store ?: return """{"images":[]}"""
    val file = File(photoStore.eventDir, "analysis/fpk-session.json")
    return if (file.isFile) file.readText() else """{"images":[]}"""
  }

  // ---------- upload ----------

  /** The last cloud address used on this phone ("" until the first upload: the app then uses its default). */
  fun cloudUrl(): String = prefs().getString("cloudUrl", null) ?: ""

  /** { state: idle | connecting | uploading | waitingScan | done | failed | cancelled, …, cloudUrl }. */
  fun uploadInfo(): JSONObject {
    val info = if (uploadEventId == eventId) JSONObject(upload.toString()) else JSONObject().put("state", "idle")
    return info.put("cloudUrl", cloudUrl())
  }

  /** The one button: every photo of the open event, with its face scan, to the cloud. */
  @Synchronized
  fun startUpload(url: String) {
    if (isUploading) return
    val photoStore = store ?: throw IllegalStateException("No event is open")
    val cleanUrl = url.trim().trimEnd('/')
    require(cleanUrl.startsWith("http://") || cleanUrl.startsWith("https://")) { "The cloud address must start with https://" }
    prefs().edit().putString("cloudUrl", cleanUrl).apply()
    val forEvent = eventId
    val name = eventName
    val job = Uploader(cleanUrl, forEvent) { fileName, sentInFile -> onUploadBytes(fileName, sentInFile) }
    uploader = job
    uploadEventId = forEvent
    isUploading = true
    sentBytes = 0L
    setUpload(JSONObject().put("state", "connecting"), force = true)
    ReceiverService.start(appContext)
    uploadWorker.execute { runUpload(job, photoStore, forEvent, name) }
  }

  fun cancelUpload() {
    uploader?.cancel()
  }

  private fun runUpload(job: Uploader, photoStore: PhotoStore, forEvent: String, name: String) {
    try {
      val cloud = job.health()
      job.putJson(
        "event.json",
        JSONObject()
          .put("id", forEvent)
          .put("name", name)
          .put("source", "framespik-c3-android")
          .put("app", C3EngineModule.VERSION)
          .put("device", "${android.os.Build.MANUFACTURER} ${android.os.Build.MODEL}")
          .put("faceModels", JSONObject()
            .put("pack", "insightface buffalo_l")
            .put("detect", "det_10g (SCRFD, 640)")
            .put("identity", "w600k_r50 (ArcFace, 512, raw)")
            .put("landmarks", "2d106det")
            .put("pipeline", "desktop album_v3"))
          .put("uploadedAt", System.currentTimeMillis()),
      )
      while (true) {
        if (job.isCancelled) throw Uploader.CloudError("cancelled")
        val all = photoStore.all()
        val photos = (0 until all.length()).map { all.getJSONObject(it) }
        val pending = photos.filter { it.optString("uploadState") != "done" }
        val ready = pending.filter { isScanFinished(it) && isCullFinished(it) }
        val doneCount = photos.size - pending.size
        val leftBytes = pending.sumOf { it.optLong("jpegBytes") + it.optLong("rawBytes") }
        val base = JSONObject()
          .put("cloudName", cloud.optString("name", "Cloud"))
          .put("photosDone", doneCount)
          .put("photosTotal", photos.size)
          .put("bytesTotal", sentBytes + leftBytes)
          .put("bytesSent", sentBytes)
        if (ready.isEmpty()) {
          if (pending.isEmpty()) break
          val waitingScans = pending.count { !isScanFinished(it) }
          if (waitingScans > 0) {
            setUpload(base.put("state", "waitingScan").put("waitingScans", waitingScans), force = true)
          } else {
            pending.filter { !isCullFinished(it) }.forEach { queueCull(it.getString("id")) }
            setUpload(base.put("state", "waitingCull").put("waitingCulls", pending.size), force = true)
          }
          Thread.sleep(SCAN_WAIT_MS)
          continue
        }
        setUpload(base.put("state", "uploading"), force = true)
        var count = doneCount
        for (photo in ready) {
          if (job.isCancelled) throw Uploader.CloudError("cancelled")
          uploadPhoto(job, photoStore, photo)
          count++
          photoStore.update(photo.getString("id"), JSONObject().put("uploadState", "done").put("uploadedAt", System.currentTimeMillis()))
            ?.let { emit("photo", JSONObject().put("photo", it)) }
          setUpload(copyUpload().put("photosDone", count), force = true)
          ReceiverService.update(appContext)
        }
      }
      val peopleFile = File(photoStore.eventDir, "people.json")
      if (peopleFile.isFile) job.putJson("people.json", cloudPeople(JSONObject(peopleFile.readText())))
      val judged = File(photoStore.eventDir, "analysis/fpk-session.json")
      val sessionFile = if (judged.isFile) judged else File(photoStore.eventDir, "cull.json")
      val session = if (sessionFile.isFile) runCatching { JSONObject(sessionFile.readText()) }.getOrNull() else null
      if (session != null) job.putJson("session.json", session)
      val all = photoStore.all()
      var faces = 0
      for (i in 0 until all.length()) faces += all.getJSONObject(i).optInt("faceCount")
      val roles = session?.optJSONObject("roles")
      job.complete(
        JSONObject()
          .put("photos", all.length())
          .put("faces", faces)
          .put("people", people?.summary()?.length() ?: 0)
          .put("bytes", sentBytes)
          .put("cull", roles ?: JSONObject())
          .put("finishedAt", System.currentTimeMillis()),
      )
      setUpload(copyUpload().put("state", "done").put("bytesSent", sentBytes).put("finishedAt", System.currentTimeMillis()), force = true)
    } catch (e: Exception) {
      val isCancel = job.isCancelled
      if (!isCancel) Log.w(TAG, "upload failed", e)
      val failed = copyUpload()
        .put("state", if (isCancel) "cancelled" else "failed")
        .put("error", if (isCancel) "" else (e.message ?: e.javaClass.simpleName))
      setUpload(failed, force = true)
    } finally {
      job.close()
      isUploading = false
      uploader = null
      if (isReceiving) ReceiverService.update(appContext) else ReceiverService.stop(appContext)
    }
  }

  /**
   * people.json as the cloud lays it out: each cover face points at the uploaded crop
   * (photos/<photoId>/crops/<n>.jpg) instead of a file on this phone.
   */
  private fun cloudPeople(local: JSONObject): JSONObject {
    val list = local.optJSONArray("people") ?: org.json.JSONArray()
    for (i in 0 until list.length()) {
      val person = list.getJSONObject(i)
      val name = File(person.optString("coverCrop")).nameWithoutExtension // "<photoId>_<n>"
      val cut = name.lastIndexOf('_')
      if (cut > 0) person.put("coverCrop", "photos/${name.substring(0, cut)}/crops/${name.substring(cut + 1)}.jpg")
      else person.remove("coverCrop")
    }
    return local
  }

  /** The cull has said its last word (or the photo has nothing to measure). */
  private fun isCullFinished(photo: JSONObject): Boolean = when (photo.optString("cullState")) {
    "done", "failed" -> true
    else -> !photo.has("jpegPath") && !photo.has("rawPath")
  }

  /** The scan has said its last word on this photo (or never will). */
  private fun isScanFinished(photo: JSONObject): Boolean = when (photo.optString("scanState")) {
    "done", "failed", "noJpeg", "" -> true
    "waitingModels" -> modelState == "failed"
    else -> !photo.has("jpegPath")
  }

  /** The Cull screen's row for this photo (shown bucket, your stars, pick), when one was saved. */
  private fun cullResultFor(photo: JSONObject): JSONObject? {
    val photoStore = store ?: return null
    val file = File(photoStore.eventDir, "analysis/cull-results.json")
    if (!file.isFile) return null
    val rows = runCatching { JSONObject(file.readText()).optJSONArray("photos") }.getOrNull() ?: return null
    val paths = listOf(photo.optString("jpegPath"), photo.optString("rawPath")).filter { it.isNotEmpty() }
    val id = photo.optString("id")
    for (i in 0 until rows.length()) {
      val row = rows.getJSONObject(i)
      val path = row.optString("path")
      if (path.isNotEmpty() && path in paths) return row
      if (row.optString("photoId") == id || row.optString("imageId") == id) return row
    }
    return null
  }

  /** JPEG, RAW, face crops, the cull and the edit, then scan.json last. */
  private fun uploadPhoto(job: Uploader, photoStore: PhotoStore, photo: JSONObject) {
    val id = photo.getString("id")
    val dir = "photos/$id"
    val record = JSONObject()
    listOf(
      "id", "camera", "stem", "receivedAt", "jpegBytes", "rawBytes", "rawExt", "scanState", "faceCount",
      "personIds", "scanMs", "scanTiming", "scanError", "starRating", "cullRole", "bucket", "isBurstWinner",
      "reason", "keepRank", "basicStatus", "userRole", "editSource", "editWhiteBalance", "editTemperatureK", "editExposureEv",
      "flag", "stars", "burstId", "burstIndex", "burstSize",
    ).forEach { key -> if (photo.has(key)) record.put(key, photo.get(key)) }
    cullResultFor(photo)?.let { row ->
      listOf("bucket", "stars", "flag", "cullRole", "burstId", "burstIndex", "burstSize", "isBurstWinner").forEach { key ->
        if (row.has(key)) record.put(key, row.get(key))
      }
      if (row.has("stars")) record.put("starRating", row.get("stars"))
    }
    photo.optString("jpegPath").takeIf { it.isNotEmpty() }?.let { File(it) }?.takeIf { it.isFile }?.let { file ->
      job.putFile("$dir/${file.name}", file)
      sentBytes += file.length()
      record.put("jpegName", file.name)
    }
    photo.optString("rawPath").takeIf { it.isNotEmpty() }?.let { File(it) }?.takeIf { it.isFile }?.let { file ->
      job.putFile("$dir/${file.name}", file)
      sentBytes += file.length()
      record.put("rawName", file.name)
    }
    val facesFile = photoStore.facesFile(id)
    val scan = if (facesFile.isFile) JSONObject(facesFile.readText()) else JSONObject().put("faces", org.json.JSONArray())
    val faces = scan.optJSONArray("faces") ?: org.json.JSONArray()
    for (i in 0 until faces.length()) {
      val face = faces.getJSONObject(i)
      val crop = face.optString("cropPath").takeIf { it.isNotEmpty() }?.let { File(it) }
      face.remove("cropPath")
      if (crop != null && crop.isFile) {
        val cloudCrop = "crops/${face.optInt("index", i)}.jpg"
        job.putFile("$dir/$cloudCrop", crop)
        face.put("crop", cloudCrop)
      }
    }
    val analysis = File(photoStore.eventDir, "analysis")
    File(analysis, "$id.cull.json").takeIf { it.isFile }?.let { file ->
      job.putFile("$dir/cull.json", file)
      sentBytes += file.length()
    }
    // editRender is not the desktop grade yet, so no edit JSON, XMP, or JPEG is sent.
    record.put("edits", "not available")
    scan.put("photo", record)
    job.putJson("$dir/scan.json", scan)
  }

  private fun onUploadBytes(fileName: String, sentInFile: Long) {
    val now = System.currentTimeMillis()
    if (now - lastUploadEvent < UPLOAD_EVENT_MS) return
    setUpload(copyUpload().put("currentFile", fileName).put("bytesSent", sentBytes + sentInFile), force = false)
  }

  // `upload` is only ever replaced, never changed in place (screens read it from another thread).
  private fun copyUpload(): JSONObject = JSONObject(upload.toString())

  private fun setUpload(state: JSONObject, force: Boolean) {
    val now = System.currentTimeMillis()
    upload = state
    if (!force && now - lastUploadEvent < UPLOAD_EVENT_MS) return
    lastUploadEvent = now
    val payload = JSONObject(state.toString()).put("cloudUrl", cloudUrl())
    payload.put("type", "upload")
    payload.put("eventId", uploadEventId)
    emitter?.invoke(payload.toString())
  }

  // ---------- helpers ----------

  private fun prefs() = appContext.getSharedPreferences(PREFS, Context.MODE_PRIVATE)

  private fun emit(type: String, payload: JSONObject) {
    payload.put("type", type)
    payload.put("eventId", eventId)
    emitter?.invoke(payload.toString())
  }

  private fun baseDir(): File = appContext.getExternalFilesDir(null) ?: appContext.filesDir

  /** Big photos live in the app's folder on shared storage: Android/data/<app>/files/events/<id>. */
  private fun eventDir(id: String): File = File(baseDir(), "events/$id")

  /** One six-digit password for this phone, kept so the camera never needs re-typing. */
  private fun password(): String {
    val prefs = prefs()
    prefs.getString("ftpPassword", null)?.let { return it }
    val created = (100000 + SecureRandom().nextInt(900000)).toString()
    prefs.edit().putString("ftpPassword", created).apply()
    return created
  }

  /**
   * The phone's addresses a camera can reach. The hotspot one comes first (Samsung names it
   * swlan0 or ap0); mobile data interfaces are left out.
   */
  fun addresses(): JSONArray {
    val found = mutableListOf<Pair<Int, JSONObject>>()
    runCatching {
      NetworkInterface.getNetworkInterfaces()?.toList().orEmpty().forEach { nic ->
        if (!nic.isUp || nic.isLoopback) return@forEach
        val name = nic.name.lowercase(Locale.ROOT)
        if (name.startsWith("rmnet") || name.startsWith("ccmni") || name.startsWith("dummy") || name.startsWith("tun")) {
          return@forEach
        }
        nic.inetAddresses.toList().filterIsInstance<Inet4Address>().forEach { address ->
          val rank = when {
            name.startsWith("swlan") || name.startsWith("ap") || name.contains("hotspot") -> 0
            name.startsWith("wlan") -> 1
            else -> 2
          }
          found += rank to JSONObject()
            .put("name", nic.name)
            .put("ip", address.hostAddress)
            .put("isHotspot", rank == 0)
        }
      }
    }
    return JSONArray().apply { found.sortedBy { it.first }.forEach { put(it.second) } }
  }
}
