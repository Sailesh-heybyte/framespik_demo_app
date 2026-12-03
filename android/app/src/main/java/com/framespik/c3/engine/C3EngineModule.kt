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

/**
 * The native photo engine, seen from JavaScript (src/native/NativeC3Engine.ts).
 * Thin: every call goes to Engine; engine events come back through onEngineEvent as JSON.
 */
class C3EngineModule(reactContext: ReactApplicationContext) : NativeC3EngineSpec(reactContext) {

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
      // Port 2121 busy, storage missing...
      promise.reject("receiver_failed", e.message ?: "Could not start the camera receiver", e)
    }
  }

  override fun stopReceiving(promise: Promise) {
    Engine.stopReceiving()
    // An upload still running keeps the service (and its notification).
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
      } catch (e: ActivityNotFoundException) {
        // try the next screen
      } catch (e: SecurityException) {
        // try the next screen
      }
    }
  }

  companion object {
    const val NAME = "C3Engine"
    const val VERSION = "0.4.0"
  }
}
