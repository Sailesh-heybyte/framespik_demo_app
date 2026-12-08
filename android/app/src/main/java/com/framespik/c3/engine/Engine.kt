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
  private const val CULL_VERSION = "desktop-python"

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
  private var cullStrictness = "M"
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
    DesktopPython.start(appContext)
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
        if (PhotoStore.kindOf(file.name) == PhotoStore.KIND_RAW && !photo.has("jpegPath")) queueCull(photo.getString("id"))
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

  private fun queueCull(photoId: String) {
    val forEvent = eventId
    cullWorker.execute {
      if (forEvent == eventId) cullOne(photoId)
    }
  }

  /**
   * Measures one photo (after its face scan, so the eyelids use the scan), develops an As Shot
   * JPEG, then re-judges the shoot. A photo already measured for this scan is left as it is.
   */
  private fun cullOne(photoId: String) {
    val photoStore = store ?: return
    val photo = photoStore.get(photoId) ?: return
    val scan = photo.optString("scanState")
    // The face scan is about to write landmarks. Wait for it, then measure with them.
    if (scan == "queued" || scan == "scanning") return
    val path = photo.optString("jpegPath").ifEmpty { photo.optString("rawPath") }
    if (path.isEmpty() || !File(path).isFile) return
    val analysis = File(photoStore.eventDir, "analysis").apply { mkdirs() }
    val edits = File(photoStore.eventDir, "edits").apply { mkdirs() }
    val cullFile = File(analysis, "$photoId.cull.json")
    val editFile = File(edits, "$photoId.jpg")
    if (photo.optString("cullVersion") == CULL_VERSION && photo.optString("cullScanState") == scan && cullFile.isFile && editFile.isFile) {
      if (photo.optString("cullState") != "done") runJudge()
      return
    }
    try {
      val fields = JSONObject().put("cullVersion", CULL_VERSION).put("cullScanState", scan).put("cullState", "measured")
      if (DesktopPython.available()) {
        cullFile.writeText(JSONObject().put("id", photoId).put("path", path).put("engine", "desktop-python").toString())
        try {
          val settings = JSONObject(DesktopPython.developPhoto(path, editFile.absolutePath, modelsDir(), profilesDir()))
          File(analysis, "$photoId.edit.json").writeText(settings.toString())
          fields.put("editPath", editFile.absolutePath)
          fields.put("editSource", settings.optString("source"))
          fields.put("editWhiteBalance", settings.optString("whiteBalance"))
          fields.put("editTemperatureK", settings.optInt("temperatureK"))
          fields.put("editExposureEv", settings.optDouble("exposureEv"))
        } catch (e: Throwable) {
          Log.w(TAG, "desktop develop failed for $photoId", e)
          fields.put("editError", e.message ?: "develop failed")
        }
      } else {
        val facesFile = photoStore.facesFile(photoId)
        val faces = if (facesFile.isFile) facesFile.readText() else "{}"
        val report = JSONObject(FpkNative.analyzePhoto(path, faces))
        report.put("id", photoId)
        report.put("camera", photo.optString("camera"))
        cullFile.writeText(report.toString())
        try {
          val settings = JSONObject(FpkNative.developPhoto(path, editFile.absolutePath))
          File(analysis, "$photoId.edit.json").writeText(settings.toString())
          fields.put("editPath", editFile.absolutePath)
          fields.put("editSource", settings.optString("source"))
          fields.put("editWhiteBalance", settings.optString("whiteBalance"))
          fields.put("editTemperatureK", settings.optInt("temperatureK"))
          fields.put("editExposureEv", settings.optDouble("exposureEv"))
        } catch (e: Throwable) {
          Log.w(TAG, "develop failed for $photoId", e)
          fields.put("editError", e.message ?: "develop failed")
        }
      }
      photoStore.update(photoId, fields)?.let { emit("photo", JSONObject().put("photo", it)) }
      runJudge()
    } catch (e: Throwable) {
      Log.w(TAG, "cull failed for $photoId", e)
      photoStore.update(photoId, JSONObject().put("cullState", "failed").put("cullError", e.message ?: "cull failed"))
        ?.let { emit("photo", JSONObject().put("photo", it)) }
    }
  }

  /** Whole-shoot stars, roles and buckets. Safe to call from the cull thread and from a screen. */
  fun runJudge(strictness: String = cullStrictness) {
    cullStrictness = strictness
    val level = when (strictness) {
      "H", "strict" -> "strict"
      "L", "lenient" -> "lenient"
      else -> "moderate"
    }
    val photoStore = store ?: return
    if (DesktopPython.available() && applyDesktopSession(photoStore, level)) return
    val analysis = File(photoStore.eventDir, "analysis")
    val photos = photoStore.all()
    val input = org.json.JSONArray()
    for (i in 0 until photos.length()) {
      val photo = photos.getJSONObject(i)
      val file = File(analysis, "${photo.getString("id")}.cull.json")
      if (!file.isFile) continue
      val report = runCatching { JSONObject(file.readText()) }.getOrNull() ?: continue
      report.put("id", photo.getString("id"))
      report.put("camera", photo.optString("camera"))
      val role = photo.optString("userRole")
      if (role.isNotEmpty()) report.put("userRole", role) else report.remove("userRole")
      val userStar = photo.optInt("userStar", 0)
      if (userStar in 1..5) report.put("userStar", userStar) else report.remove("userStar")
      val userBucket = photo.optString("userBucket")
      if (userBucket.isNotEmpty()) report.put("userBucket", userBucket) else report.remove("userBucket")
      report.put("strictness", level)
      input.put(report)
    }
    if (input.length() == 0) return
    val session = synchronized(judgeLock) { JSONObject(FpkNative.judgeSession(input.toString())) }
    analysis.mkdirs()
    File(analysis, "fpk-session.json").writeText(session.toString())
    val images = session.optJSONArray("images") ?: return
    for (i in 0 until images.length()) {
      val image = images.getJSONObject(i)
      val fields = JSONObject().put("cullState", "done")
      listOf(
        "starRating", "cullRole", "bucket", "isBurstWinner", "burstId", "burstSize", "burstIndex",
        "stackKind", "reason", "keepRank", "basicStatus", "basicReason", "qualityScore", "flags",
      ).forEach { key -> if (image.has(key)) fields.put(key, image.get(key)) }
      photoStore.update(image.getString("id"), fields)?.let { emit("photo", JSONObject().put("photo", it)) }
    }
  }

  /**
   * Desktop analyze_paths on every JPEG and RAW of the open event.
   * Returns false when Python did not produce a session, so the C++ judge can run.
   */
  private fun applyDesktopSession(photoStore: PhotoStore, level: String): Boolean {
    val photos = photoStore.all()
    val paths = mutableListOf<String>()
    val idByPath = HashMap<String, String>()
    val idByName = HashMap<String, String>()
    for (i in 0 until photos.length()) {
      val photo = photos.getJSONObject(i)
      val id = photo.getString("id")
      listOf("jpegPath", "rawPath").forEach { key ->
        val path = photo.optString(key)
        if (path.isNotEmpty() && File(path).isFile) {
          paths += path
          idByPath[File(path).absolutePath] = id
          idByName[File(path).name] = id
        }
      }
    }
    if (paths.isEmpty()) return false
    return try {
      val session = synchronized(judgeLock) {
        JSONObject(DesktopPython.analyzePaths(paths, level, modelsDir(), profilesDir(), facesByPath(photoStore).toString()))
      }
      val analysis = File(photoStore.eventDir, "analysis").apply { mkdirs() }
      File(analysis, "fpk-session.json").writeText(session.toString())
      val images = session.optJSONArray("images") ?: return false
      for (i in 0 until images.length()) {
        val image = images.getJSONObject(i)
        val path = image.optString("path")
        val id = idByPath[path].orEmpty().ifEmpty { idByPath[File(path).absolutePath].orEmpty() }
          .ifEmpty { idByName[File(path).name].orEmpty() }
          .ifEmpty { idByName[image.optString("fileName")].orEmpty() }
        if (id.isEmpty()) continue
        val fields = JSONObject().put("cullState", "done").put("cullEngine", "desktop-python")
        listOf(
          "starRating", "cullRole", "bucket", "isBurstWinner", "burstId", "burstSize", "burstIndex",
          "stackKind", "reason", "keepRank", "basicStatus", "basicReason", "qualityScore", "flags",
        ).forEach { key -> if (image.has(key)) fields.put(key, image.get(key)) }
        photoStore.update(id, fields)?.let { emit("photo", JSONObject().put("photo", it)) }
      }
      true
    } catch (e: Throwable) {
      Log.w(TAG, "desktop cull failed, using the on-phone fallback", e)
      false
    }
  }

  private fun facesByPath(photoStore: PhotoStore): JSONObject {
    val map = JSONObject()
    val photos = photoStore.all()
    for (i in 0 until photos.length()) {
      val photo = photos.getJSONObject(i)
      val faces = photoStore.facesFile(photo.getString("id"))
      if (!faces.isFile) continue
      listOf("jpegPath", "rawPath").forEach { key ->
        val path = photo.optString(key)
        if (path.isNotEmpty()) {
          map.put(path, faces.absolutePath)
          map.put(File(path).name, faces.absolutePath)
        }
      }
    }
    return map
  }

  private fun modelsDir(): File = File(baseDir(), "models").apply { mkdirs() }

  private fun profilesDir(): File = File(baseDir(), "camera-profiles").apply { mkdirs() }

  /** The photographer's choice. Empty role returns the photo to the engine's judgement. */
  fun setCullDecision(photoId: String, role: String, star: Int = 0, bucket: String = ""): JSONObject {
    require(role.isEmpty() || role == "Best" || role == "Review" || role == "Rejected") { "Unknown cull choice" }
    val photoStore = store ?: throw IllegalStateException("No event is open")
    val patch = JSONObject()
    if (role.isEmpty() && star !in 1..5 && bucket.isEmpty()) {
      patch.put("userRole", "")
      patch.put("userStar", 0)
      patch.put("userBucket", "")
    } else {
      if (role.isNotEmpty()) patch.put("userRole", role)
      if (star in 1..5) patch.put("userStar", star)
      if (bucket.isNotEmpty()) patch.put("userBucket", bucket)
    }
    photoStore.update(photoId, patch) ?: throw IllegalArgumentException("No such photo")
    runJudge()
    return photoStore.get(photoId) ?: throw IllegalArgumentException("No such photo")
  }

  /** Written by the Edit screen after As Shot develop, so the preview and the upload see the file. */
  fun recordEdit(photoId: String, editPath: String, settings: JSONObject? = null) {
    val fields = JSONObject().put("editPath", editPath).put("editWhiteBalance", "asShot")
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

  /** JPEG, RAW, face crops, the cull and the edit, then scan.json last. */
  private fun uploadPhoto(job: Uploader, photoStore: PhotoStore, photo: JSONObject) {
    val id = photo.getString("id")
    val dir = "photos/$id"
    val record = JSONObject()
    listOf(
      "id", "camera", "stem", "receivedAt", "jpegBytes", "rawBytes", "rawExt", "scanState", "faceCount",
      "personIds", "scanMs", "scanTiming", "scanError", "starRating", "cullRole", "bucket", "isBurstWinner",
      "reason", "keepRank", "basicStatus", "userRole", "editSource", "editWhiteBalance", "editTemperatureK", "editExposureEv",
    ).forEach { key -> if (photo.has(key)) record.put(key, photo.get(key)) }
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
    File(analysis, "$id.edit.json").takeIf { it.isFile }?.let { file ->
      job.putFile("$dir/edit.json", file)
      sentBytes += file.length()
    }
    photo.optString("editPath").takeIf { it.isNotEmpty() }?.let { File(it) }?.takeIf { it.isFile }?.let { file ->
      job.putFile("$dir/edit.jpg", file)
      sentBytes += file.length()
      record.put("editName", "edit.jpg")
    }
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
