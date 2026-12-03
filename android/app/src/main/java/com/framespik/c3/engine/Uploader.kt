package com.framespik.c3.engine

import android.os.Build
import org.json.JSONObject
import java.io.File
import java.io.FileInputStream
import java.net.HttpURLConnection
import java.net.URL
import java.net.URLEncoder
import java.security.MessageDigest
import java.util.concurrent.Executors
import java.util.concurrent.TimeUnit

/**
 * Sends one event to the cloud: every photo (JPEG, RAW) with its face scan (faces JSON with the
 * 512-number embeddings, landmarks, quality; the aligned 112 face crops), then the people.
 *
 * Two clouds speak the same protocol: DemoCloud on the PC (scripts/demo-cloud.js) and the live
 * Framespik Cloud on Vercel (cloud/). Files never go through the cloud's own server: for each file
 * the phone asks where to send it, then sends it there (on Vercel: straight to Blob storage):
 *   GET  /v1/health
 *   POST /v1/events/<event>/uploads    { path, size, sha256 } → { method, url, headers }
 *   <method> <url>                     body = the file, with those headers
 *   POST /v1/events/<event>/complete   body = summary JSON
 *
 * Cloud layout per event:
 *   event.json, people.json, manifest.json
 *   photos/<photoId>/<DSC01234.JPG | .ARW>, scan.json, crops/<n>.jpg
 *
 * Resumes per photo: a photo marked uploadState "done" is never sent again.
 *
 * A link can stall without failing (a USB tunnel or hotspot dropping mid-file): a write then blocks
 * forever. The watchdog closes any connection with no progress for STALL_MS, so it fails and is
 * retried; cancel() closes the open connection at once.
 */
class Uploader(
  private val baseUrl: String,
  private val eventId: String,
  private val onProgress: (fileName: String, sentInFile: Long) -> Unit,
) {
  @Volatile var isCancelled = false
    private set
  @Volatile private var current: HttpURLConnection? = null
  @Volatile private var lastActivity = 0L
  @Volatile private var isStalled = false

  private val watchdog = Executors.newSingleThreadScheduledExecutor { task ->
    Thread(task, "c3-upload-watchdog").apply { isDaemon = true }
  }

  init {
    watchdog.scheduleWithFixedDelay({
      val connection = current
      if (connection != null && System.currentTimeMillis() - lastActivity > STALL_MS) {
        isStalled = true
        connection.disconnect()
      }
    }, WATCH_EVERY_S, WATCH_EVERY_S, TimeUnit.SECONDS)
  }

  fun cancel() {
    isCancelled = true
    current?.disconnect()
  }

  /** Stops the watchdog; call once the upload has ended. */
  fun close() {
    watchdog.shutdownNow()
  }

  class CloudError(message: String) : Exception(message)

  fun health(): JSONObject {
    val connection = open("GET", "/v1/health")
    try {
      val code = connection.responseCode
      if (code != 200) throw CloudError("Cloud answered $code")
      return JSONObject(connection.inputStream.bufferedReader().readText())
    } finally {
      release(connection)
    }
  }

  fun putJson(path: String, json: JSONObject) = putBytes(path, json.toString().toByteArray())

  fun putBytes(path: String, bytes: ByteArray) {
    val hash = sha256(bytes)
    withRetry(path) {
      val target = target(path, bytes.size.toLong(), hash)
      val connection = openTarget(target)
      try {
        connection.setFixedLengthStreamingMode(bytes.size)
        connection.outputStream.use { it.write(bytes) }
        ensureOk(connection)
      } finally {
        release(connection)
      }
    }
  }

  /** Streams a file in 64 KB pieces, reporting bytes sent. */
  fun putFile(path: String, file: File) {
    val hash = sha256(file)
    withRetry(path) {
      onProgress(file.name, 0)
      val target = target(path, file.length(), hash)
      val connection = openTarget(target)
      try {
        connection.setFixedLengthStreamingMode(file.length())
        connection.outputStream.use { out ->
          FileInputStream(file).use { input ->
            val buffer = ByteArray(CHUNK)
            var sent = 0L
            while (true) {
              if (isCancelled) throw CloudError("cancelled")
              val read = input.read(buffer)
              if (read < 0) break
              out.write(buffer, 0, read)
              lastActivity = System.currentTimeMillis()
              sent += read
              onProgress(file.name, sent)
            }
          }
        }
        ensureOk(connection)
      } finally {
        release(connection)
      }
    }
  }

  fun complete(summary: JSONObject) {
    val bytes = summary.toString().toByteArray()
    withRetry("complete") {
      val connection = open("POST", "/v1/events/${encode(eventId)}/complete")
      try {
        connection.setRequestProperty("Content-Type", "application/json")
        connection.setFixedLengthStreamingMode(bytes.size)
        connection.outputStream.use { it.write(bytes) }
        ensureOk(connection)
      } finally {
        release(connection)
      }
    }
  }

  // ---------- helpers ----------

  private class Target(val method: String, val url: String, val headers: JSONObject)

  /** Asks the cloud where (and how) to send one file. */
  private fun target(path: String, size: Long, hash: String): Target {
    val request = JSONObject().put("path", path).put("size", size).put("sha256", hash).toString().toByteArray()
    val connection = open("POST", "/v1/events/${encode(eventId)}/uploads")
    try {
      connection.setRequestProperty("Content-Type", "application/json")
      connection.setFixedLengthStreamingMode(request.size)
      connection.outputStream.use { it.write(request) }
      ensureOk(connection)
      val answer = JSONObject(connection.inputStream.bufferedReader().readText())
      return Target(answer.optString("method", "PUT"), answer.getString("url"), answer.optJSONObject("headers") ?: JSONObject())
    } finally {
      release(connection)
    }
  }

  private fun openTarget(target: Target): HttpURLConnection {
    val connection = URL(target.url).openConnection() as HttpURLConnection
    connection.requestMethod = target.method
    connection.connectTimeout = CONNECT_TIMEOUT_MS
    connection.readTimeout = READ_TIMEOUT_MS
    connection.doInput = true
    connection.doOutput = true
    target.headers.keys().forEach { key -> connection.setRequestProperty(key, target.headers.getString(key)) }
    lastActivity = System.currentTimeMillis()
    current = connection
    return connection
  }

  private fun open(method: String, path: String): HttpURLConnection {
    val connection = URL(baseUrl.trimEnd('/') + path).openConnection() as HttpURLConnection
    connection.requestMethod = method
    connection.connectTimeout = CONNECT_TIMEOUT_MS
    connection.readTimeout = READ_TIMEOUT_MS
    connection.setRequestProperty("User-Agent", "FramespikC3/${C3EngineModule.VERSION} (${Build.MODEL})")
    connection.doInput = true
    if (method != "GET") connection.doOutput = true
    lastActivity = System.currentTimeMillis()
    current = connection
    return connection
  }

  private fun release(connection: HttpURLConnection) {
    if (current === connection) current = null
    connection.disconnect()
  }

  private fun ensureOk(connection: HttpURLConnection) {
    val code = connection.responseCode
    if (code !in 200..299) {
      val text = runCatching { connection.errorStream?.bufferedReader()?.readText() }.getOrNull().orEmpty()
      throw CloudError("Cloud answered $code ${text.take(200)}".trim())
    }
  }

  /** A dropped link or a busy PC: try again after 1, 3, 5, 5 s. Cancel stops at once. */
  private fun withRetry(what: String, block: () -> Unit) {
    var attempt = 0
    while (true) {
      try {
        block()
        return
      } catch (e: Exception) {
        if (isCancelled) throw CloudError("cancelled")
        val reason = if (isStalled) "the connection stalled" else (e.message ?: e.javaClass.simpleName)
        isStalled = false
        attempt++
        if (attempt >= RETRIES) throw CloudError("$what: $reason")
        Thread.sleep(BACKOFF_MS[minOf(attempt - 1, BACKOFF_MS.size - 1)])
      }
    }
  }

  companion object {
    private const val CHUNK = 64 * 1024
    private const val RETRIES = 5
    private val BACKOFF_MS = longArrayOf(1000L, 3000L, 5000L)
    private const val STALL_MS = 20_000L
    private const val WATCH_EVERY_S = 5L
    private const val CONNECT_TIMEOUT_MS = 5000
    private const val READ_TIMEOUT_MS = 60000

    private fun encode(part: String): String = URLEncoder.encode(part, "UTF-8").replace("+", "%20")

    fun sha256(bytes: ByteArray): String = hex(MessageDigest.getInstance("SHA-256").digest(bytes))

    fun sha256(file: File): String {
      val digest = MessageDigest.getInstance("SHA-256")
      FileInputStream(file).use { input ->
        val buffer = ByteArray(CHUNK)
        while (true) {
          val read = input.read(buffer)
          if (read < 0) break
          digest.update(buffer, 0, read)
        }
      }
      return hex(digest.digest())
    }

    private fun hex(bytes: ByteArray): String = bytes.joinToString("") { "%02x".format(it) }
  }
}
