package app.gamedeck.play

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
import android.os.Process
import android.system.OsConstants
import app.gamedeck.Language
import app.gamedeck.R

/** Tells Android a game is running, so it is not frozen or closed when the player looks elsewhere. */
class GameService : Service() {
    override fun attachBaseContext(base: Context) = super.attachBaseContext(Language.wrap(base))

    override fun onBind(intent: Intent?): IBinder? = null

    /** The app was swiped away: nothing of the game may stay behind holding memory. */
    override fun onTaskRemoved(rootIntent: Intent?) {
        // The player's own doing, and nothing to tell of.
        GameActivity.lastRun(this).delete()
        WinePrograms.signal(OsConstants.SIGKILL)
        stopSelf()
        Process.killProcess(Process.myPid())
    }

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        getSystemService(NotificationManager::class.java)
            .createNotificationChannel(NotificationChannel(CHANNEL, getString(R.string.games), NotificationManager.IMPORTANCE_LOW))
        val back = PendingIntent.getActivity(
            this, 0,
            Intent(this, GameActivity::class.java).addFlags(Intent.FLAG_ACTIVITY_REORDER_TO_FRONT),
            PendingIntent.FLAG_IMMUTABLE,
        )
        val notification = Notification.Builder(this, CHANNEL)
            .setSmallIcon(R.drawable.ic_play)
            .setContentTitle(intent?.getStringExtra(EXTRA_TITLE))
            .setOngoing(true)
            .setContentIntent(back)
            .build()
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.UPSIDE_DOWN_CAKE) {
            startForeground(ID, notification, ServiceInfo.FOREGROUND_SERVICE_TYPE_SPECIAL_USE)
        } else {
            startForeground(ID, notification)
        }
        return START_NOT_STICKY
    }

    companion object {
        const val EXTRA_TITLE = "title"
        private const val CHANNEL = "games"
        private const val ID = 2
    }
}
