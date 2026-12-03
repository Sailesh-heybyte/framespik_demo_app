package com.framespik.c3.engine

import java.io.BufferedInputStream
import java.io.File
import java.io.FileInputStream
import java.io.FileOutputStream
import java.io.InputStream
import java.net.HttpURLConnection
import java.net.URL
import java.security.MessageDigest
import java.util.zip.ZipInputStream

/**
 * The three InsightFace buffalo_l models the desktop uses (utility/model_store.py):
 *   face-detect   = det_10g.onnx   (SCRFD)
 *   face-identity = w600k_r50.onnx (ArcFace, the 512-number embedding)
 *   face-landmarks= 2d106det.onnx  (106 points, eyes and mouth for culling)
 *
 * They are downloaded once into the app's folder. A desktop .fpkm copy (scrambled ONNX) placed
 * in the same folder also works: it is unscrambled in memory, as on the desktop.
 */
class ModelFiles(private val dir: File) {

  class Spec(val key: String, val onnxName: String, val fpkmName: String, val minBytes: Long)

  fun interface Progress {
    fun onProgress(doneBytes: Long, totalBytes: Long)
  }

  init {
    dir.mkdirs()
  }

  fun isReady(): Boolean = SPECS.all { find(it) != null }

  /** A plain ONNX file ONNX Runtime can open by path (no copy in memory), or null for .fpkm. */
  fun onnxPathOf(spec: Spec): String? = find(spec)?.takeIf { it.name.endsWith(".onnx") }?.absolutePath

  /** The model's bytes: plain ONNX, or a desktop .fpkm unscrambled. */
  fun bytesOf(spec: Spec): ByteArray {
    val file = find(spec) ?: throw IllegalStateException("${spec.onnxName} is not on this phone")
    return if (file.name.endsWith(".fpkm")) readFpkm(file, Int.MAX_VALUE) else file.readBytes()
  }

  /** The first bytes of the model (enough for its first graph nodes). */
  private fun headOf(spec: Spec): ByteArray {
    val file = find(spec) ?: throw IllegalStateException("${spec.onnxName} is not on this phone")
    if (file.name.endsWith(".fpkm")) return readFpkm(file, HEAD_BYTES)
    FileInputStream(file).use { input ->
      val head = ByteArray(minOf(HEAD_BYTES.toLong(), file.length()).toInt())
      var offset = 0
      while (offset < head.size) {
        val read = input.read(head, offset, head.size - offset)
        if (read < 0) break
        offset += read
      }
      return head
    }
  }

  /** Input mean / std the way InsightFace picks them (ArcFaceONNX / Landmark read the graph). */
  fun meanStdOf(spec: Spec, otherStd: Double): Pair<Double, Double> {
    val names = runCatching { firstNodeNames(headOf(spec), 8) }.getOrDefault(emptyList())
    var sub = false
    var mul = false
    names.forEachIndexed { index, name ->
      if (name.startsWith("Sub") || name.startsWith("_minus")) sub = true
      if (name.startsWith("Mul") || name.startsWith("_mul")) mul = true
      if (index < 3 && name == "bn_data") {
        sub = true
        mul = true
      }
    }
    return if (sub && mul) 0.0 to 1.0 else 127.5 to otherStd
  }

  private fun find(spec: Spec): File? =
    listOf(File(dir, spec.fpkmName), File(dir, spec.onnxName)).firstOrNull { it.isFile && it.length() >= spec.minBytes }

  // ---------- download ----------

  /**
   * Gets every missing model. First the single files; if that host fails, the official
   * InsightFace buffalo_l.zip, unpacked on the fly (only the three files are kept).
   */
  fun download(progress: Progress) {
    val missing = SPECS.filter { find(it) == null }
    if (missing.isEmpty()) return
    try {
      downloadSingles(missing, progress)
    } catch (e: Exception) {
      downloadZip(SPECS.filter { find(it) == null }, progress)
    }
    val stillMissing = SPECS.filter { find(it) == null }
    if (stillMissing.isNotEmpty()) {
      throw IllegalStateException("Could not get ${stillMissing.joinToString { it.onnxName }}")
    }
  }

  private fun downloadSingles(specs: List<Spec>, progress: Progress) {
    val total = specs.sumOf { SIZES[it.key] ?: 0L }
    var done = 0L
    specs.forEach { spec ->
      val part = File(dir, spec.onnxName + ".part")
      open("$SINGLE_BASE/${spec.onnxName}").use { input ->
        FileOutputStream(part).use { out ->
          val buffer = ByteArray(BUFFER)
          var lastReport = 0L
          while (true) {
            val read = input.read(buffer)
            if (read < 0) break
            out.write(buffer, 0, read)
            done += read
            if (done - lastReport > REPORT_EVERY) {
              lastReport = done
              progress.onProgress(done, total)
            }
          }
        }
      }
      if (part.length() < spec.minBytes) throw IllegalStateException("${spec.onnxName} is incomplete")
      part.renameTo(File(dir, spec.onnxName))
    }
    progress.onProgress(total, total)
  }

  private fun downloadZip(specs: List<Spec>, progress: Progress) {
    if (specs.isEmpty()) return
    val wanted = specs.associateBy { it.onnxName }
    var done = 0L
    var lastReport = 0L
    ZipInputStream(BufferedInputStream(open(ZIP_URL), BUFFER)).use { zip ->
      while (true) {
        val entry = zip.nextEntry ?: break
        val name = entry.name.substringAfterLast('/')
        val spec = wanted[name]
        val buffer = ByteArray(BUFFER)
        if (spec == null) {
          while (true) {
            val read = zip.read(buffer)
            if (read < 0) break
            done += read
            if (done - lastReport > REPORT_EVERY) {
              lastReport = done
              progress.onProgress(done, ZIP_BYTES)
            }
          }
          continue
        }
        val part = File(dir, "$name.part")
        FileOutputStream(part).use { out ->
          while (true) {
            val read = zip.read(buffer)
            if (read < 0) break
            out.write(buffer, 0, read)
            done += read
            if (done - lastReport > REPORT_EVERY) {
              lastReport = done
              progress.onProgress(done, ZIP_BYTES)
            }
          }
        }
        if (part.length() >= spec.minBytes) part.renameTo(File(dir, name)) else part.delete()
      }
    }
    progress.onProgress(ZIP_BYTES, ZIP_BYTES)
  }

  private fun open(url: String): InputStream {
    var current = url
    repeat(5) {
      val connection = URL(current).openConnection() as HttpURLConnection
      connection.connectTimeout = 20_000
      connection.readTimeout = 60_000
      connection.instanceFollowRedirects = false
      val code = connection.responseCode
      if (code in 300..399) {
        current = connection.getHeaderField("Location") ?: throw IllegalStateException("bad redirect")
        connection.disconnect()
        return@repeat
      }
      if (code != 200) {
        connection.disconnect()
        throw IllegalStateException("download failed ($code)")
      }
      return BufferedInputStream(connection.inputStream, BUFFER)
    }
    throw IllegalStateException("too many redirects")
  }

  // ---------- desktop .fpkm ----------

  /** 16-byte header ("FPKM", version, kind, length), then ONNX bytes XOR a SHA-256 key stream. */
  private fun readFpkm(file: File, limit: Int): ByteArray {
    FileInputStream(file).use { input ->
      val head = ByteArray(16)
      if (input.read(head) != 16 || String(head, 0, 4) != "FPKM") return file.readBytes()
      var length = 0L
      for (i in 0 until 8) length = length or ((head[8 + i].toLong() and 0xff) shl (8 * i))
      val payload = ByteArray(minOf(length, limit.toLong()).toInt())
      var offset = 0
      while (offset < payload.size) {
        val read = input.read(payload, offset, payload.size - offset)
        if (read < 0) throw IllegalStateException("${file.name} is truncated")
        offset += read
      }
      val key = keyStream()
      for (i in payload.indices) payload[i] = (payload[i].toInt() xor key[i % key.size].toInt()).toByte()
      return payload
    }
  }

  private fun keyStream(): ByteArray {
    val out = ByteArray(KEY_BLOCK)
    var filled = 0
    var counter = 0
    val seed = "framespik.model-file.v1".toByteArray()
    while (filled < KEY_BLOCK) {
      val digest = MessageDigest.getInstance("SHA-256")
      digest.update(seed)
      digest.update(byteArrayOf(counter.toByte(), (counter shr 8).toByte(), (counter shr 16).toByte(), (counter shr 24).toByte()))
      val block = digest.digest()
      val take = minOf(block.size, KEY_BLOCK - filled)
      System.arraycopy(block, 0, out, filled, take)
      filled += take
      counter += 1
    }
    return out
  }

  companion object {
    val DETECT = Spec("faceDetect", "det_10g.onnx", "face-detect.fpkm", 1_000_000)
    val IDENTITY = Spec("faceIdentity", "w600k_r50.onnx", "face-identity.fpkm", 50_000_000)
    val LANDMARKS = Spec("faceLandmarks", "2d106det.onnx", "face-landmarks.fpkm", 1_000_000)
    val SPECS = listOf(DETECT, IDENTITY, LANDMARKS)

    private const val SINGLE_BASE = "https://huggingface.co/public-data/insightface/resolve/main/models/buffalo_l"
    private const val ZIP_URL = "https://github.com/deepinsight/insightface/releases/download/v0.7/buffalo_l.zip"
    private const val ZIP_BYTES = 288_000_000L
    private val SIZES = mapOf("faceDetect" to 16_900_000L, "faceIdentity" to 174_400_000L, "faceLandmarks" to 5_100_000L)
    private const val BUFFER = 256 * 1024
    private const val REPORT_EVERY = 1_000_000L
    private const val KEY_BLOCK = 4096
    private const val HEAD_BYTES = 4 * 1024 * 1024

    /**
     * Names of the first graph nodes, read straight from the ONNX protobuf
     * (ModelProto.graph = field 7, GraphProto.node = field 1, NodeProto.name = field 3).
     */
    fun firstNodeNames(model: ByteArray, count: Int): List<String> {
      val graph = findField(model, 0, model.size, 7) ?: return emptyList()
      val names = mutableListOf<String>()
      var pos = graph.first
      val graphEnd = minOf(graph.second, model.size)
      while (pos < graphEnd && names.size < count) {
        val (tag, afterTag) = readVarint(model, pos)
        val field = (tag shr 3).toInt()
        val wire = (tag and 7).toInt()
        if (wire != 2) {
          pos = skip(model, afterTag, wire)
          continue
        }
        val (length, start) = readVarint(model, afterTag)
        val end = start + length.toInt()
        if (end > model.size) break
        if (field == 1) {
          val name = findField(model, start, end, 3)
          names += if (name == null) "" else String(model, name.first, name.second - name.first)
        }
        pos = end
      }
      return names
    }

    /** First length-delimited field `wanted` inside [start, end): its byte range. */
    private fun findField(data: ByteArray, start: Int, end: Int, wanted: Int): Pair<Int, Int>? {
      var pos = start
      while (pos < end) {
        val (tag, afterTag) = readVarint(data, pos)
        val field = (tag shr 3).toInt()
        val wire = (tag and 7).toInt()
        if (wire == 2) {
          val (length, from) = readVarint(data, afterTag)
          val to = from + length.toInt()
          if (field == wanted) return from to to
          if (to > data.size) return null
          pos = to
        } else {
          pos = skip(data, afterTag, wire)
        }
      }
      return null
    }

    private fun readVarint(data: ByteArray, start: Int): Pair<Long, Int> {
      var result = 0L
      var shift = 0
      var pos = start
      while (true) {
        val b = data[pos].toInt() and 0xff
        pos += 1
        result = result or ((b and 0x7f).toLong() shl shift)
        if (b and 0x80 == 0) return result to pos
        shift += 7
      }
    }

    private fun skip(data: ByteArray, pos: Int, wire: Int): Int = when (wire) {
      0 -> readVarint(data, pos).second
      1 -> pos + 8
      5 -> pos + 4
      2 -> readVarint(data, pos).let { it.second + it.first.toInt() }
      else -> data.size
    }
  }
}
