package com.framespik.c3.engine

import java.io.BufferedInputStream
import java.io.File
import java.io.FileOutputStream
import java.net.HttpURLConnection
import java.net.URL

/**
 * Measured Lightroom tables from desktop v5.0.3. They are not in the APK.
 *
 * Host [NAME] (384,709,223 bytes, SHA-256 [SHA256]) at an HTTPS address and set [URL].
 * A file already at files/fpk-edit/edit-data.bin is used when its SHA-256 matches,
 * which is how an adb push is checked.
 */
class EditDataFiles(private val dir: File) {

  fun file(): File {
    dir.mkdirs()
    val dest = File(dir, NAME)
    if (dest.isFile) {
      if (Uploader.sha256(dest) == SHA256) return dest
      dest.delete()
    }
    if (URL.isEmpty()) {
      throw IllegalStateException(
        "edit-data.bin is not on this phone. Host the v5.0.3 file ($SHA256) and set EditDataFiles.URL, or copy it to ${dest.absolutePath}",
      )
    }
    val part = File(dir, "$NAME.part")
    open(URL).use { input ->
      FileOutputStream(part).use { out -> input.copyTo(out) }
    }
    if (Uploader.sha256(part) != SHA256) {
      part.delete()
      throw IllegalStateException("edit-data.bin download did not match $SHA256")
    }
    if (!part.renameTo(dest)) throw IllegalStateException("could not store edit-data.bin")
    return dest
  }

  private fun open(url: String): BufferedInputStream {
    var current = url
    repeat(5) {
      val connection = URL(current).openConnection() as HttpURLConnection
      connection.connectTimeout = 20_000
      connection.readTimeout = 120_000
      connection.instanceFollowRedirects = false
      val code = connection.responseCode
      if (code in 300..399) {
        current = connection.getHeaderField("Location") ?: throw IllegalStateException("bad redirect")
        connection.disconnect()
        return@repeat
      }
      if (code != 200) {
        connection.disconnect()
        throw IllegalStateException("edit-data.bin download failed ($code)")
      }
      return BufferedInputStream(connection.inputStream, 256 * 1024)
    }
    throw IllegalStateException("too many redirects")
  }

  companion object {
    const val NAME = "edit-data.bin"
    const val SHA256 = "5588bdabdad7976ec66045f3e98cf9007c275cca807a0d8bf767b2fbe4f0541d"

    /** Empty until the owner hosts the file. Do not invent an address. */
    const val URL = ""
  }
}
