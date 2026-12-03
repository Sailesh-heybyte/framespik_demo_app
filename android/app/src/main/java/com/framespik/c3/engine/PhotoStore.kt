package com.framespik.c3.engine

import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.graphics.Matrix
import android.media.ExifInterface
import org.json.JSONArray
import org.json.JSONObject
import java.io.File
import java.io.FileOutputStream
import java.util.Locale

/**
 * The photos of one event on this phone, and their index (photos.jsonl, one line per change).
 *
 * A camera set to RAW + JPEG sends two files per shot (DSC01234.ARW and DSC01234.JPG). Both
 * belong to one photo: the id is camera + file stem, so whichever arrives first makes the photo
 * and the other is attached to it (desktop raw_pairs.py, without the wait: the tile shows at once).
 */
class PhotoStore(val eventDir: File) {
  private val indexFile = File(eventDir, "photos.jsonl")
  private val thumbDir = File(eventDir, ".thumbs")
  val facesDir = File(eventDir, "faces")
  val cropsDir = File(eventDir, "faces/crops")
  private val photos = LinkedHashMap<String, JSONObject>()

  init {
    eventDir.mkdirs()
    thumbDir.mkdirs()
    cropsDir.mkdirs()
    if (indexFile.isFile) {
      indexFile.forEachLine { line ->
        if (line.isNotBlank()) {
          runCatching { JSONObject(line) }.getOrNull()?.let { photos[it.getString("id")] = it }
        }
      }
    }
  }

  fun cameraDir(user: String): File = File(eventDir, user).apply { mkdirs() }

  @Synchronized
  fun all(): JSONArray = JSONArray().apply { photos.values.forEach { put(it) } }

  @Synchronized
  fun count(): Int = photos.size

  @Synchronized
  fun get(id: String): JSONObject? = photos[id]?.let { JSONObject(it.toString()) }

  /** Photos whose JPEG has not been face-scanned yet, oldest first. */
  @Synchronized
  fun unscanned(): List<String> =
    photos.values.filter { it.has("jpegPath") && it.optString("scanState") != "done" }.map { it.getString("id") }

  /** Merges `fields` into the photo and records the change. Returns the photo as it is now. */
  @Synchronized
  fun update(id: String, fields: JSONObject): JSONObject? {
    val photo = photos[id] ?: return null
    fields.keys().forEach { key -> photo.put(key, fields.get(key)) }
    photo.put("updatedAt", System.currentTimeMillis())
    indexFile.appendText(photo.toString() + "\n")
    return JSONObject(photo.toString())
  }

  fun facesFile(id: String): File = File(facesDir, "$id.json")

  /**
   * Adds a received file to its photo. Returns the photo as it is now.
   * Several cameras send at once, so the slow part (the preview) is made before taking the lock;
   * only the quick merge into the photo is locked.
   */
  fun addFile(user: String, file: File): JSONObject {
    val stem = file.nameWithoutExtension.uppercase(Locale.ROOT)
    val id = "$user-$stem"
    val kind = kindOf(file.name)
    val thumb = if (kind == KIND_JPEG) makeThumb(file, id) else null
    // A RAW's own preview has its own file name, so it never clashes with the JPEG's thumbnail.
    val rawThumb = if (kind == KIND_RAW) rawPreview(file, "$id.raw") else null
    synchronized(this) {
      val photo = photos[id] ?: JSONObject().apply {
        put("id", id)
        put("camera", user)
        put("stem", stem)
        put("receivedAt", System.currentTimeMillis())
      }
      // A new or re-sent file: this photo goes to the cloud again with the next upload.
      photo.remove("uploadState")
      when (kind) {
        KIND_JPEG -> {
          photo.put("jpegPath", file.absolutePath)
          photo.put("jpegBytes", file.length())
          // A JPEG (also one sent again) is face-scanned next.
          photo.put("scanState", "queued")
          thumb?.let {
            photo.put("thumbPath", it.path)
            photo.put("width", it.width)
            photo.put("height", it.height)
          }
        }
        KIND_RAW -> {
          photo.put("rawPath", file.absolutePath)
          photo.put("rawBytes", file.length())
          photo.put("rawExt", file.extension.uppercase(Locale.ROOT))
          if (!photo.has("thumbPath")) rawThumb?.let { photo.put("thumbPath", it) }
          // Faces are read from the JPEG; a RAW alone waits for its JPEG.
          if (!photo.has("jpegPath")) photo.put("scanState", "noJpeg")
        }
        else -> photo.put("otherPath", file.absolutePath)
      }
      photo.put("updatedAt", System.currentTimeMillis())
      photos[id] = photo
      indexFile.appendText(photo.toString() + "\n")
      return JSONObject(photo.toString())
    }
  }


  // ---------- previews ----------

  private class Thumb(val path: String, val width: Int, val height: Int)

  /** Small upright copy for the gallery (the camera JPEG is 7000 px wide). */
  private fun makeThumb(jpeg: File, id: String): Thumb? = runCatching {
    val bounds = BitmapFactory.Options().apply { inJustDecodeBounds = true }
    BitmapFactory.decodeFile(jpeg.absolutePath, bounds)
    if (bounds.outWidth <= 0) return null
    var sample = 1
    while (maxOf(bounds.outWidth, bounds.outHeight) / (sample * 2) >= THUMB_LONG_SIDE) sample *= 2
    val bitmap = BitmapFactory.decodeFile(
      jpeg.absolutePath,
      BitmapFactory.Options().apply { inSampleSize = sample },
    ) ?: return null
    val rotation = rotationOf(jpeg)
    val upright = rotate(bitmap, rotation)
    val target = File(thumbDir, "$id.jpg")
    FileOutputStream(target).use { upright.compress(Bitmap.CompressFormat.JPEG, 82, it) }
    if (upright !== bitmap) upright.recycle()
    bitmap.recycle()
    val turned = rotation == 90 || rotation == 270
    Thumb(
      target.absolutePath,
      if (turned) bounds.outHeight else bounds.outWidth,
      if (turned) bounds.outWidth else bounds.outHeight,
    )
  }.getOrNull()

  /** A RAW alone: the small preview the camera stores inside it. */
  private fun rawPreview(raw: File, id: String): String? = runCatching {
    val exif = ExifInterface(raw.absolutePath)
    val bytes = exif.thumbnail ?: return null
    val target = File(thumbDir, "$id.jpg")
    target.writeBytes(bytes)
    target.absolutePath
  }.getOrNull()

  private fun rotationOf(file: File): Int =
    when (ExifInterface(file.absolutePath).getAttributeInt(ExifInterface.TAG_ORIENTATION, 1)) {
      ExifInterface.ORIENTATION_ROTATE_90 -> 90
      ExifInterface.ORIENTATION_ROTATE_180 -> 180
      ExifInterface.ORIENTATION_ROTATE_270 -> 270
      else -> 0
    }

  private fun rotate(bitmap: Bitmap, degrees: Int): Bitmap {
    if (degrees == 0) return bitmap
    val matrix = Matrix().apply { postRotate(degrees.toFloat()) }
    return Bitmap.createBitmap(bitmap, 0, 0, bitmap.width, bitmap.height, matrix, true)
  }

  companion object {
    const val KIND_JPEG = "jpeg"
    const val KIND_RAW = "raw"
    const val KIND_OTHER = "other"
    private const val THUMB_LONG_SIDE = 480

    private val JPEG_EXTS = setOf("jpg", "jpeg", "jpe", "jfif")

    // Same list as the desktop's RAW_STILL_EXTS for the cameras photographers use.
    private val RAW_EXTS = setOf(
      "arw", "srf", "sr2", "cr2", "cr3", "crw", "nef", "nrw", "raf", "orf", "rw2", "pef", "dng", "srw", "3fr", "iiq", "rwl", "x3f",
    )

    fun kindOf(name: String): String {
      val ext = name.substringAfterLast('.', "").lowercase(Locale.ROOT)
      return when (ext) {
        in JPEG_EXTS -> KIND_JPEG
        in RAW_EXTS -> KIND_RAW
        else -> KIND_OTHER
      }
    }
  }
}
