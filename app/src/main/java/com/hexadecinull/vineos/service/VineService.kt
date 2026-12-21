package com.hexadecinull.vineos.service

import android.annotation.SuppressLint
import android.app.Notification
import android.app.PendingIntent
import android.app.Service
import android.content.Context
import android.content.Intent
import android.net.wifi.WifiManager
import android.os.Build
import android.os.IBinder
import android.os.PowerManager
import androidx.core.app.NotificationCompat
import androidx.core.app.NotificationManagerCompat
import com.hexadecinull.vineos.MainActivity
import com.hexadecinull.vineos.R
import com.hexadecinull.vineos.VineApplication.Companion.CHANNEL_VM_RUNNING
import com.hexadecinull.vineos.domain.VineVMManager
import com.hexadecinull.vineos.util.LocaleHelper
import com.hexadecinull.vineos.util.Permissions
import com.hexadecinull.vineos.util.VineLog
import dagger.hilt.android.AndroidEntryPoint
import javax.inject.Inject
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.withTimeoutOrNull

/** Foreground service that keeps the process alive while instances run, with a running count and a stop all action. */
@AndroidEntryPoint
class VineService : Service() {
    @Inject lateinit var vmManager: VineVMManager

    private var wakeLock: PowerManager.WakeLock? = null
    private var wifiLock: WifiManager.WifiLock? = null

    override fun onCreate() {
        super.onCreate()
        requested = true
        enterForeground(lastCount)
    }

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        enterForeground(intent?.getIntExtra(EXTRA_RUNNING, lastCount) ?: lastCount)
        when (intent?.action) {
            null, ACTION_STOP -> leave()
            ACTION_STOP_ALL -> vmManager.stopAllInstances()
            else -> applyKeepAlive(intent.getBooleanExtra(EXTRA_KEEP_ALIVE, false))
        }
        return START_NOT_STICKY
    }

    override fun onBind(intent: Intent?): IBinder? = null

    override fun onDestroy() {
        releaseLocks()
        foregroundFlow.value = false
        requested = false
        super.onDestroy()
    }

    private fun enterForeground(count: Int) {
        lastCount = count
        startForeground(NOTIF_ID, buildNotification(this, count))
        foregroundFlow.value = true
    }

    private fun leave() {
        releaseLocks()
        stopForeground(STOP_FOREGROUND_REMOVE)
        stopSelf()
    }

    private fun applyKeepAlive(enabled: Boolean) {
        if (!enabled) {
            releaseLocks()
            return
        }
        if (wakeLock == null) {
            val pm = getSystemService(Context.POWER_SERVICE) as PowerManager
            wakeLock = pm.newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "BanyanOS:keepalive").apply {
                setReferenceCounted(false)
                acquire()
            }
        }
        if (wifiLock == null) {
            val wm = applicationContext.getSystemService(Context.WIFI_SERVICE) as? WifiManager
            val mode = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q) {
                WifiManager.WIFI_MODE_FULL_LOW_LATENCY
            } else {
                @Suppress("DEPRECATION")
                WifiManager.WIFI_MODE_FULL_HIGH_PERF
            }
            wifiLock = wm?.createWifiLock(mode, "BanyanOS:keepalive")?.apply {
                setReferenceCounted(false)
                runCatching { acquire() }
            }
        }
        VineLog.i(VineLog.TAG_ENGINE, "Keep-alive locks held")
    }

    private fun releaseLocks() {
        runCatching { wakeLock?.takeIf { it.isHeld }?.release() }
        runCatching { wifiLock?.takeIf { it.isHeld }?.release() }
        wakeLock = null
        wifiLock = null
    }

    companion object {
        const val ACTION_START = "com.hexadecinull.vineos.START_SERVICE"
        const val ACTION_STOP = "com.hexadecinull.vineos.STOP_SERVICE"
        const val ACTION_STOP_ALL = "com.hexadecinull.vineos.STOP_ALL"
        const val EXTRA_RUNNING = "com.hexadecinull.vineos.extra.RUNNING"
        const val EXTRA_KEEP_ALIVE = "com.hexadecinull.vineos.extra.KEEP_ALIVE"
        private const val NOTIF_ID = 1001

        private val foregroundFlow = MutableStateFlow(false)
        val foreground: StateFlow<Boolean> = foregroundFlow

        @Volatile var requested: Boolean = false
            private set

        @Volatile private var lastCount = 0

        /** Waits until startForeground has really run, so the manager does not stop the service before it ever became foreground. */
        suspend fun awaitForeground(timeoutMs: Long): Boolean = withTimeoutOrNull(timeoutMs) { foregroundFlow.first { it } } == true

        /** The intent that starts the service, carrying the running count and the keep alive choice. */
        fun startIntent(context: Context, runningCount: Int, keepAlive: Boolean): Intent = Intent(context, VineService::class.java)
            .setAction(ACTION_START)
            .putExtra(EXTRA_RUNNING, runningCount)
            .putExtra(EXTRA_KEEP_ALIVE, keepAlive)

        /** Also used for the very first startForeground call, which must happen within seconds of startForegroundService. */
        fun buildNotification(base: Context, runningCount: Int): Notification {
            val context = LocaleHelper.wrap(base)
            val contentText = if (runningCount <= 0) {
                context.getString(R.string.notif_starting)
            } else {
                context.getString(R.string.notif_running, runningCount)
            }
            val openApp = PendingIntent.getActivity(
                context,
                0,
                Intent(context, MainActivity::class.java).addFlags(Intent.FLAG_ACTIVITY_SINGLE_TOP),
                PendingIntent.FLAG_UPDATE_CURRENT or PendingIntent.FLAG_IMMUTABLE,
            )
            val stopAll = PendingIntent.getService(
                context,
                1,
                Intent(context, VineService::class.java).setAction(ACTION_STOP_ALL),
                PendingIntent.FLAG_UPDATE_CURRENT or PendingIntent.FLAG_IMMUTABLE,
            )
            return NotificationCompat.Builder(context, CHANNEL_VM_RUNNING)
                .setContentTitle(context.getString(R.string.app_name))
                .setContentText(contentText)
                .setSmallIcon(R.drawable.ic_notification)
                .setContentIntent(openApp)
                .addAction(0, context.getString(R.string.notif_stop_all), stopAll)
                .setCategory(NotificationCompat.CATEGORY_SERVICE)
                .setForegroundServiceBehavior(NotificationCompat.FOREGROUND_SERVICE_IMMEDIATE)
                .setOngoing(true)
                .setSilent(true)
                .build()
        }

        /** Updates the notification text when the number of running instances changes, the permission is checked in Permissions. */
        @SuppressLint("MissingPermission")
        fun postCount(context: Context, runningCount: Int) {
            lastCount = runningCount
            if (Permissions.notificationsGranted(context) && foregroundFlow.value) {
                NotificationManagerCompat.from(context).notify(NOTIF_ID, buildNotification(context, runningCount))
            }
        }
    }
}
