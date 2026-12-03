package com.framespik.c3.engine

import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.app.Service
import android.content.Context
import android.content.Intent
import android.content.pm.ServiceInfo
import android.os.Build
import android.os.IBinder
import android.os.PowerManager
import androidx.core.app.NotificationCompat
import androidx.core.app.ServiceCompat
import androidx.core.content.ContextCompat

/**
 * Keeps the camera receiver and the upload alive with the screen off or the app in the background
 * (a foreground service with a quiet notification). The work itself is in Engine.
 */
class ReceiverService : Service() {
  private var wakeLock: PowerManager.WakeLock? = null

  override fun onBind(intent: Intent?): IBinder? = null

  override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
    Engine.init(this)
    if (intent?.action == ACTION_STOP) {
      Engine.stopReceiving()
      Engine.cancelUpload()
      stopSelf()
      return START_NOT_STICKY
    }
    val notification = build(this)
    ServiceCompat.startForeground(
      this,
      NOTIFICATION_ID,
      notification,
      if (Build.VERSION.SDK_INT >= 34) ServiceInfo.FOREGROUND_SERVICE_TYPE_SPECIAL_USE else 0,
    )
    if (wakeLock == null) {
      val power = getSystemService(Context.POWER_SERVICE) as PowerManager
      wakeLock = power.newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "framespik:c3-receiver").apply {
        setReferenceCounted(false)
        acquire(WAKE_LOCK_MS)
      }
    }
    if (!Engine.isBusy) {
      // Restarted by Android after the app was killed: nothing to keep alive.
      stopSelf()
      return START_NOT_STICKY
    }
    return START_STICKY
  }

  override fun onDestroy() {
    wakeLock?.let { if (it.isHeld) it.release() }
    wakeLock = null
    super.onDestroy()
  }

  companion object {
    private const val CHANNEL_ID = "c3-receiver"
    private const val NOTIFICATION_ID = 2121
    private const val ACTION_STOP = "com.framespik.c3.STOP_RECEIVING"
    // A wedding day; renewed every time the service is (re)started.
    private const val WAKE_LOCK_MS = 12 * 60 * 60 * 1000L

    fun start(context: Context) {
      ContextCompat.startForegroundService(context, Intent(context, ReceiverService::class.java))
    }

    fun stop(context: Context) {
      context.stopService(Intent(context, ReceiverService::class.java))
    }

    /** Refreshes the notification text ("12 photos · 1 camera", "8 of 40 photos in the cloud"). */
    fun update(context: Context) {
      if (!Engine.isBusy) return
      val manager = context.getSystemService(Context.NOTIFICATION_SERVICE) as NotificationManager
      manager.notify(NOTIFICATION_ID, build(context))
    }

    private fun build(context: Context): Notification {
      val manager = context.getSystemService(Context.NOTIFICATION_SERVICE) as NotificationManager
      if (Build.VERSION.SDK_INT >= 26 && manager.getNotificationChannel(CHANNEL_ID) == null) {
        manager.createNotificationChannel(
          NotificationChannel(CHANNEL_ID, "Camera receiver", NotificationManager.IMPORTANCE_LOW),
        )
      }
      val open = context.packageManager.getLaunchIntentForPackage(context.packageName)?.let {
        PendingIntent.getActivity(context, 0, it, PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_UPDATE_CURRENT)
      }
      val stop = PendingIntent.getService(
        context,
        1,
        Intent(context, ReceiverService::class.java).setAction(ACTION_STOP),
        PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_UPDATE_CURRENT,
      )
      val (title, text) = Engine.serviceText()
      return NotificationCompat.Builder(context, CHANNEL_ID)
        .setSmallIcon(android.R.drawable.ic_menu_camera)
        .setContentTitle(title)
        .setContentText(text)
        .setOngoing(true)
        .setOnlyAlertOnce(true)
        .setContentIntent(open)
        .addAction(0, "Stop", stop)
        .build()
    }
  }
}
