package com.framespik.c3.engine

import android.content.Context
import android.util.Log
import com.chaquo.python.Python
import com.chaquo.python.android.AndroidPlatform
import org.json.JSONArray
import java.io.File

/**
 * The desktop cullGrade package, running in-process (Chaquopy).
 * Cull and edit call this first. The C++ engine remains the fallback when Python cannot start.
 */
object DesktopPython {
  private const val TAG = "C3Python"

  @Volatile private var started = false
  @Volatile var lastError: String = ""
    private set

  fun start(context: Context) {
    if (started) return
    try {
      if (!Python.isStarted()) {
        Python.start(AndroidPlatform(context.applicationContext))
      }
      started = true
      lastError = ""
    } catch (e: Throwable) {
      lastError = e.message ?: "Python did not start"
      Log.w(TAG, "Python did not start", e)
    }
  }

  fun available(): Boolean = started && lastError.isEmpty()

  fun analyzePaths(paths: List<String>, strictness: String, modelsDir: File, profilesDir: File, facesByPath: String): String {
    val module = Python.getInstance().getModule("framespik_phone")
    val payload = JSONArray(paths).toString()
    return module.callAttr(
      "analyze_paths",
      payload,
      strictness,
      modelsDir.absolutePath,
      profilesDir.absolutePath,
      facesByPath,
    ).toString()
  }

  fun developPhoto(src: String, dest: String, modelsDir: File, profilesDir: File): String {
    val module = Python.getInstance().getModule("framespik_phone")
    return module.callAttr(
      "develop_photo",
      src,
      dest,
      modelsDir.absolutePath,
      profilesDir.absolutePath,
    ).toString()
  }
}
