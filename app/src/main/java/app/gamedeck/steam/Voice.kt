package app.gamedeck.steam

import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.app.Service
import android.content.Context
import android.content.Intent
import android.content.pm.ServiceInfo
import android.os.IBinder
import app.gamedeck.R
import app.gamedeck.SignInActivity

/**
 * Keeps a conversation by voice going while the player is elsewhere, in a game most of all. The talk
 * itself is Steam's chat page; this only holds the app and its microphone alive, and says so.
 */
class Voice : Service() {
    override fun onBind(intent: Intent?): IBinder? = null

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        if (intent?.action == LEAVE) {
            left?.invoke()
            stopSelf()
            return START_NOT_STICKY
        }
        getSystemService(NotificationManager::class.java).createNotificationChannel(
            NotificationChannel(CHANNEL, getString(R.string.steam_voice_on), NotificationManager.IMPORTANCE_LOW),
        )
        val open = PendingIntent.getActivity(this, 0, Intent(this, SignInActivity::class.java), PendingIntent.FLAG_IMMUTABLE)
        val leave = PendingIntent.getService(this, 0, Intent(this, Voice::class.java).setAction(LEAVE), PendingIntent.FLAG_IMMUTABLE)
        val notification = Notification.Builder(this, CHANNEL)
            .setSmallIcon(R.drawable.ic_call)
            .setContentTitle(getString(R.string.steam_voice_on))
            .setOngoing(true)
            .setContentIntent(open)
            .addAction(Notification.Action.Builder(null, getString(R.string.steam_voice_leave), leave).build())
            .build()
        try {
            startForeground(ID, notification, ServiceInfo.FOREGROUND_SERVICE_TYPE_MICROPHONE)
        } catch (e: Exception) {
            // Refused from the background: the talk goes on for as long as the app is left alone.
            stopSelf()
        }
        return START_NOT_STICKY
    }

    /** The app was swiped away, and the talk with it. */
    override fun onTaskRemoved(rootIntent: Intent?) = stopSelf()

    companion object {
        private const val CHANNEL = "voice"
        private const val ID = 3
        private const val LEAVE = "leave"

        /** What ends the talk when the notification asks for it. */
        var left: (() -> Unit)? = null

        fun start(context: Context) {
            context.startForegroundService(Intent(context, Voice::class.java))
        }

        fun stop(context: Context) {
            context.stopService(Intent(context, Voice::class.java))
        }
    }
}
