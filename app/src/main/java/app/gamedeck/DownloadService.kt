package app.gamedeck

import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.app.Service
import android.content.Context
import android.content.Intent
import android.content.pm.ServiceInfo
import android.net.wifi.WifiManager
import android.os.Handler
import android.os.IBinder
import android.os.Looper
import android.os.PowerManager
import app.gamedeck.play.AntiCheat
import app.gamedeck.play.Programs
import app.gamedeck.play.SteamChoice
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancel
import kotlinx.coroutines.coroutineScope
import kotlinx.coroutines.launch
import kotlinx.coroutines.runInterruptible
import java.io.IOException

/** What the one running or last stopped download is doing. */
data class Download(
    val appId: Int,
    val name: String,
    val done: Long = 0,
    val total: Long = 0,
    val running: Boolean = true,
    val error: Int? = null,
    val missingSpace: Long = 0,
)

/** The state of downloads, for the screen. Read and observed on the main thread. */
object Downloads {
    private val main = Handler(Looper.getMainLooper())
    var current: Download? = null
        private set
    var listener: (() -> Unit)? = null

    fun publish(next: Download?) {
        main.post {
            current = next
            listener?.invoke()
        }
    }
}

/** Keeps a download going while the app is in the background or the screen is off. */
class DownloadService : Service() {
    private val scope = CoroutineScope(Dispatchers.IO + SupervisorJob())
    private var job: Job? = null
    private lateinit var wake: PowerManager.WakeLock
    private lateinit var wifi: WifiManager.WifiLock

    override fun attachBaseContext(base: Context) = super.attachBaseContext(Language.wrap(base))

    override fun onBind(intent: Intent?): IBinder? = null

    override fun onCreate() {
        super.onCreate()
        wake = getSystemService(PowerManager::class.java).newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "gamedeck:download")
        @Suppress("DEPRECATION")
        wifi = getSystemService(WifiManager::class.java).createWifiLock(WifiManager.WIFI_MODE_FULL_HIGH_PERF, "gamedeck:download")
        getSystemService(NotificationManager::class.java)
            .createNotificationChannel(NotificationChannel(CHANNEL, getString(R.string.downloads), NotificationManager.IMPORTANCE_LOW))
    }

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        val appId = intent?.getIntExtra(EXTRA_APP, 0) ?: 0
        val name = intent?.getStringExtra(EXTRA_NAME).orEmpty()
        val session = SignIn.session ?: SessionStore(this).load()
        if (intent?.action == ACTION_PAUSE || appId == 0 || session == null) {
            job?.cancel()
            if (job == null) stopSelf()
            return START_NOT_STICKY
        }
        startForeground(ID, notification(name, 0), ServiceInfo.FOREGROUND_SERVICE_TYPE_DATA_SYNC)
        if (job?.isActive == true) return START_NOT_STICKY
        if (!wake.isHeld) wake.acquire(MAX_HOLD)
        if (!wifi.isHeld) wifi.acquire()
        Downloads.publish(Download(appId, name))
        job = scope.launch { download(session, appId, name) }.also { started ->
            started.invokeOnCompletion {
                job = null
                release()
                stopForeground(STOP_FOREGROUND_REMOVE)
                stopSelf()
            }
        }
        return START_NOT_STICKY
    }

    private suspend fun download(session: Session, appId: Int, name: String) {
        var state = Download(appId, name)
        var shown = 0L
        try {
            runInterruptible { SteamLink(session, SteamLink.loginId(this@DownloadService)) }.use { link ->
                coroutineScope {
                    GameContent(link, this).use { content ->
                        val files = content.files(appId)
                        Programs.save(this@DownloadService, appId, content.launchOptions(appId))
                        AntiCheat.save(this@DownloadService, appId, content.valveAntiCheat(appId))
                        SteamChoice.learn(this@DownloadService, link, content, appId, session, files)
                        Installer(content, Games.folder(this@DownloadService, appId)) { done, total ->
                            synchronized(this@DownloadService) {
                                state = state.copy(done = done, total = total)
                                val now = System.currentTimeMillis()
                                if (now - shown >= 500) {
                                    shown = now
                                    Downloads.publish(state)
                                    val percent = if (total > 0) (done * 100 / total).toInt() else 0
                                    getSystemService(NotificationManager::class.java).notify(ID, notification(name, percent))
                                }
                            }
                        }.install(files)
                    }
                }
            }
            Games.complete(this, appId)
            SteamChoice.scan(this, appId)
            Downloads.publish(null)
        } catch (e: CancellationException) {
            Downloads.publish(state.copy(running = false))
            throw e
        } catch (e: Exception) {
            // Steam's errors can carry addresses with tokens, so only the kind of error is kept.
            val message = when (e) {
                is NoSpaceException -> R.string.error_space
                is NotAvailableException -> R.string.error_not_available
                is SteamException -> R.string.error_web_session
                is IOException -> R.string.error_network
                else -> R.string.error_download
            }
            Downloads.publish(state.copy(running = false, error = message, missingSpace = (e as? NoSpaceException)?.missing ?: 0))
        }
    }

    /** Android limits how long a background download may run each day. */
    override fun onTimeout(startId: Int, fgsType: Int) {
        job?.cancel()
        stopSelf()
    }

    override fun onDestroy() {
        scope.cancel()
        release()
        super.onDestroy()
    }

    private fun release() {
        if (wake.isHeld) wake.release()
        if (wifi.isHeld) wifi.release()
    }

    private fun notification(name: String, percent: Int): Notification = Notification.Builder(this, CHANNEL)
        .setSmallIcon(android.R.drawable.stat_sys_download)
        .setContentTitle(name)
        .setProgress(100, percent, percent == 0)
        .setOngoing(true)
        .setOnlyAlertOnce(true)
        .setContentIntent(
            PendingIntent.getActivity(this, 0, Intent(this, SignInActivity::class.java), PendingIntent.FLAG_IMMUTABLE),
        )
        .build()

    companion object {
        private const val CHANNEL = "downloads"
        private const val ID = 1
        private const val ACTION_PAUSE = "pause"
        private const val EXTRA_APP = "app"
        private const val EXTRA_NAME = "name"
        private const val MAX_HOLD = 6L * 3600 * 1000

        fun start(context: Context, appId: Int, name: String) {
            context.startForegroundService(
                Intent(context, DownloadService::class.java).putExtra(EXTRA_APP, appId).putExtra(EXTRA_NAME, name),
            )
        }

        fun pause(context: Context) {
            context.startService(Intent(context, DownloadService::class.java).setAction(ACTION_PAUSE))
        }
    }
}
