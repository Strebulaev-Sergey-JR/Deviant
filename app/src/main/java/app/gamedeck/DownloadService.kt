package app.gamedeck

import android.app.Activity
import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.app.Service
import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.content.pm.PackageManager
import android.content.pm.ServiceInfo
import android.net.ConnectivityManager
import android.net.Network
import android.net.NetworkCapabilities
import android.net.wifi.WifiManager
import android.os.Build
import android.os.Handler
import android.os.IBinder
import android.os.Looper
import android.os.PowerManager
import android.util.Log
import app.gamedeck.play.AntiCheat
import app.gamedeck.play.Facts
import app.gamedeck.play.GameActivity
import app.gamedeck.play.Programs
import app.gamedeck.play.SteamChoice
import app.gamedeck.stores.ContentSource
import app.gamedeck.stores.Store
import app.gamedeck.stores.StoreAccounts
import app.gamedeck.stores.StoreBusy
import app.gamedeck.stores.StoreContent
import app.gamedeck.stores.StoreIds
import app.gamedeck.stores.StoreLaunch
import app.gamedeck.stores.StoreRefused
import app.gamedeck.stores.StoreUnsupported
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancel
import kotlinx.coroutines.coroutineScope
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.job
import kotlinx.coroutines.launch
import kotlinx.coroutines.runInterruptible
import org.json.JSONArray
import org.json.JSONObject
import java.io.IOException
import java.util.concurrent.ExecutionException
import java.util.concurrent.TimeoutException

/**
 * What the one running or last stopped download is doing. [waiting] is one that goes on by itself
 * once there is Wi-Fi again, and [left] how many seconds it still takes, or 0 while that is unknown.
 */
data class Download(
    val appId: Int,
    val name: String,
    val done: Long = 0,
    val total: Long = 0,
    val running: Boolean = true,
    val error: Int? = null,
    val missingSpace: Long = 0,
    val waiting: Boolean = false,
    val left: Long = 0,
    /** The files that are there are being read through, at the player's asking. */
    val checking: Boolean = false,
) {
    /** Another one has to wait its turn behind it. */
    val busy get() = running || waiting
}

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

/** The games that wait for the one being downloaded, in the order they were asked for. */
object DownloadQueue {
    private fun prefs(context: Context) = context.getSharedPreferences("queue", Context.MODE_PRIVATE)

    fun all(context: Context): List<Pair<Int, String>> {
        val array = JSONArray(prefs(context).getString("games", null) ?: "[]")
        return (0 until array.length()).map { array.getJSONObject(it) }.map { it.getInt("app") to it.getString("name") }
    }

    fun has(context: Context, appId: Int) = all(context).any { it.first == appId }

    fun add(context: Context, appId: Int, name: String) {
        if (!has(context, appId)) save(context, all(context) + (appId to name))
    }

    /** Whether the files of a game are to be read through. Kept until that has been done. */
    fun checks(context: Context, appId: Int) = appId.toString() in prefs(context).getStringSet("check", null).orEmpty()

    fun setCheck(context: Context, appId: Int, on: Boolean) {
        val all = prefs(context).getStringSet("check", null).orEmpty()
        prefs(context).edit().putStringSet("check", if (on) all + appId.toString() else all - appId.toString()).apply()
    }

    fun remove(context: Context, appId: Int) = save(context, all(context).filter { it.first != appId })

    /** Moves one a place forward in the line. */
    fun up(context: Context, appId: Int) {
        val games = all(context).toMutableList()
        val at = games.indexOfFirst { it.first == appId }
        if (at <= 0) return
        games.add(at - 1, games.removeAt(at))
        save(context, games)
    }

    fun clear(context: Context) {
        save(context, emptyList())
        stopped(context)
    }

    /** The download that goes on or waits, kept so that it goes on after the app's process has ended. */
    class Going(val appId: Int, val name: String, val mobile: Boolean)

    fun going(context: Context): Going? {
        val kept = prefs(context)
        val name = kept.getString("going_name", null) ?: return null
        return Going(kept.getInt("going_app", 0), name, kept.getBoolean("going_mobile", false))
    }

    fun setGoing(context: Context, appId: Int, name: String, mobile: Boolean) =
        prefs(context).edit().putInt("going_app", appId).putString("going_name", name).putBoolean("going_mobile", mobile).apply()

    fun stopped(context: Context) = prefs(context).edit().remove("going_app").remove("going_name").remove("going_mobile").apply()

    /** The download of [appId] is over: the next in line is what goes on now. */
    fun over(context: Context, appId: Int) {
        if (going(context)?.appId != appId) return
        val next = all(context).firstOrNull()
        if (next == null) stopped(context) else setGoing(context, next.first, next.second, mobile = false)
    }

    /** The line was asked for by one account and is not for another to go on with. */
    fun belongsTo(context: Context, account: String) {
        val before = prefs(context).getString("account", null)
        if (before == account) return
        if (before != null) drop(context, Store.STEAM)
        prefs(context).edit().putString("account", account).apply()
    }

    /** Takes the games of one store out of the line, and stops waiting for one of them. */
    fun drop(context: Context, store: Store) {
        save(context, all(context).filter { StoreIds.store(it.first) != store })
        if (going(context)?.let { StoreIds.store(it.appId) == store } == true) stopped(context)
    }

    private fun save(context: Context, games: List<Pair<Int, String>>) {
        val array = JSONArray(games.map { JSONObject().put("app", it.first).put("name", it.second) })
        prefs(context).edit().putString("games", array.toString()).apply()
    }

    /** Whether the player wants downloads to go on while a game is played. */
    fun duringGames(context: Context) = prefs(context).getBoolean("during_games", false)

    fun setDuringGames(context: Context, on: Boolean) = prefs(context).edit().putBoolean("during_games", on).apply()
}

/**
 * Keeps a download going while the app is in the background or the screen is off. One that was not
 * asked for on mobile data waits when Wi-Fi goes, and goes on when it is back.
 */
class DownloadService : Service() {
    private val scope = CoroutineScope(Dispatchers.IO + SupervisorJob())
    private val main = Handler(Looper.getMainLooper())
    @Volatile private var job: Job? = null

    /** The game [job] downloads, and whether it may use data that costs. */
    private var current: Pair<Int, String>? = null
    private var mobile = false

    /** The game that waits for Wi-Fi. */
    @Volatile private var held: Pair<Int, String>? = null

    /** Whether the download of [job] is complete, and only the game's code is still being translated. */
    @Volatile private var translating = false

    /** Whether the next in line may start once [job] is over. */
    @Volatile private var onward = false

    /** The last start asked of the service: stopping must not take a later one with it. */
    private var lastStart = 0

    /** Gets the phone ready for its first game meanwhile, and is not held up by a pause. */
    private var ready: Job? = null
    private lateinit var wake: PowerManager.WakeLock
    private lateinit var wifi: WifiManager.WifiLock

    private val networks = object : ConnectivityManager.NetworkCallback() {
        override fun onCapabilitiesChanged(network: Network, capabilities: NetworkCapabilities) = changed(
            !capabilities.hasCapability(NetworkCapabilities.NET_CAPABILITY_NOT_METERED) &&
                !capabilities.hasCapability(NetworkCapabilities.NET_CAPABILITY_TEMPORARILY_NOT_METERED),
        )
    }

    override fun attachBaseContext(base: Context) = super.attachBaseContext(Language.wrap(base))

    override fun onBind(intent: Intent?): IBinder? = null

    private var sampler: Sampler? = null

    override fun onCreate() {
        super.onCreate()
        Measure.mark(this, "download: began")
        sampler = Sampler.start(this, "download")
        wake = getSystemService(PowerManager::class.java).newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "gamedeck:download")
        @Suppress("DEPRECATION")
        wifi = getSystemService(WifiManager::class.java).createWifiLock(WifiManager.WIFI_MODE_FULL_HIGH_PERF, "gamedeck:download")
        channels(this)
        getSystemService(ConnectivityManager::class.java).registerDefaultNetworkCallback(networks, main)
    }

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        lastStart = startId
        // Without an intent Android has started the service again, after it ended the app.
        val restarted = if (intent == null) DownloadQueue.going(this) else null
        if (intent == null && (restarted == null || GameActivity.running(this) && !DownloadQueue.duringGames(this))) {
            stopSelf(startId)
            return START_NOT_STICKY
        }
        val appId = intent?.getIntExtra(EXTRA_APP, 0) ?: restarted?.appId ?: 0
        val name = intent?.getStringExtra(EXTRA_NAME) ?: restarted?.name.orEmpty()
        val anyNetwork = intent?.getBooleanExtra(EXTRA_MOBILE, false) ?: (restarted?.mobile == true)
        val session = session()
        if (intent?.action == ACTION_PAUSE) {
            pauseAll(intent)
            return START_NOT_STICKY
        }
        val fetches = intent?.action != ACTION_READY && canFetch(appId, session)
        val going = current?.takeIf { job?.isActive == true }
        val title = going?.second ?: if (fetches) name else getString(R.string.preparing_windows)
        try {
            startForeground(ID, progress(title, going?.first ?: appId, Downloads.current?.takeIf { going != null }), ServiceInfo.FOREGROUND_SERVICE_TYPE_DATA_SYNC)
        } catch (e: IllegalStateException) {
            // Android does not let every restart work behind the player's back: the next opening does it.
            Log.w("Deviant", "not allowed to go on in the background", e)
            stopSelf(startId)
            return START_NOT_STICKY
        }
        hold()
        if (ready?.isActive != true && Phone.canPlay) {
            ready = scope.launch { getReady() }.also { started -> started.invokeOnCompletion { main.post { ended(started) } } }
        }
        if (fetches) request(session, appId, name, anyNetwork)
        stopIfDone()
        // Sticky while a download is in hand, so that Android starts it again if it ends the app.
        return if (job != null || held != null) START_STICKY else START_NOT_STICKY
    }

    private fun pauseAll(intent: Intent) {
        // At a sign-out, or a cancel, nothing is left to be seen or gone on with.
        val forget = intent.getBooleanExtra(EXTRA_FORGET, false)
        val paused = held ?: current?.takeIf { job?.isActive == true && !translating }
        if (!intent.getBooleanExtra(EXTRA_RESUMABLE, false)) DownloadQueue.stopped(this)
        if (forget) {
            held = null
            current = null
            onward = false
            job?.cancel()
            Downloads.publish(null)
        }
        held?.let {
            held = null
            Downloads.publish(Downloads.current?.copy(running = false, waiting = false))
        }
        job?.cancel()
        // Pressed in the notification, which would otherwise just be gone.
        if (intent.getBooleanExtra(EXTRA_SAY, false) && paused != null) sayStopped(paused.first, paused.second)
        stopIfDone()
    }

    private fun sayStopped(appId: Int, name: String) {
        getSystemService(NotificationManager::class.java).notify(
            TAG_END,
            appId,
            Notification.Builder(this, CHANNEL)
                .setSmallIcon(android.R.drawable.stat_sys_download_done)
                .setContentTitle(name)
                .setContentText(getString(R.string.download_paused))
                .setContentIntent(open(this, appId, ShellActivity.SHOW))
                .addAction(action(this, R.string.resume_short, again(this, appId, name, mobile)))
                .setAutoCancel(true)
                .build(),
        )
    }

    private fun session() = SignIn.session ?: SessionStore(this).load()

    /** Steam's games need its sign-in, the others that of their own store. */
    private fun canFetch(appId: Int, session: Session?) = when {
        appId > 0 -> session != null
        appId < 0 -> StoreAccounts.connected(this, StoreIds.store(appId))
        else -> false
    }

    /** Starts it, puts it in line, or has it wait for Wi-Fi. */
    private fun request(session: Session?, appId: Int, name: String, anyNetwork: Boolean) {
        // What was said of it before is over.
        getSystemService(NotificationManager::class.java).cancel(TAG_END, appId)
        // A translation makes way, as the game's start can do it as well.
        if (translating) {
            translating = false
            onward = false
            job?.cancel()
        } else if (job?.isActive == true) {
            if (current?.first == appId) mobile = mobile || anyNetwork else line(appId, name)
            return
        }
        held?.takeIf { it.first != appId }?.let {
            if (!anyNetwork) return line(appId, name)
            DownloadQueue.add(this, it.first, it.second)
        }
        held = null
        DownloadQueue.remove(this, appId)
        if (!anyNetwork && getSystemService(ConnectivityManager::class.java).isActiveNetworkMetered) {
            await(appId, name)
        } else {
            begin(session, appId, name, anyNetwork)
        }
    }

    private fun line(appId: Int, name: String) {
        DownloadQueue.add(this, appId, name)
        Downloads.listener?.invoke()
    }

    private fun begin(session: Session?, appId: Int, name: String, anyNetwork: Boolean) {
        // One that is still ending after a pause has the same files in its hands.
        val before = job
        current = appId to name
        mobile = anyNetwork
        onward = false
        DownloadQueue.setGoing(this, appId, name, anyNetwork)
        hold()
        val was = Downloads.current?.takeIf { it.appId == appId }
        Downloads.publish(Download(appId, name, was?.done ?: 0, was?.total ?: 0, checking = DownloadQueue.checks(this, appId)))
        getSystemService(NotificationManager::class.java).notify(ID, progress(name, appId, null))
        job = scope.launch {
            before?.join()
            download(session, appId, name)
        }.also { started -> started.invokeOnCompletion { main.post { ended(started) } } }
    }

    /** Puts it by until there is Wi-Fi. */
    private fun await(appId: Int, name: String) {
        held = appId to name
        DownloadQueue.setGoing(this, appId, name, mobile = false)
        val was = Downloads.current?.takeIf { it.appId == appId }
        val checking = DownloadQueue.checks(this, appId)
        Downloads.publish(Download(appId, name, was?.done ?: 0, was?.total ?: 0, running = false, waiting = true, checking = checking))
    }

    private fun changed(metered: Boolean) {
        if (metered) {
            val going = current
            if (!mobile && !translating && job?.isActive == true && going != null) {
                await(going.first, going.second)
                job?.cancel()
                stopIfDone()
            }
        } else {
            val waiting = held ?: return
            val session = session()
            if (!canFetch(waiting.first, session)) return
            held = null
            begin(session, waiting.first, waiting.second, anyNetwork = false)
        }
    }

    private fun ended(which: Job) {
        if (ready === which) ready = null
        if (job === which) {
            job = null
            if (onward) next()
        }
        stopIfDone()
    }

    private fun next() {
        val session = session()
        // A game that is being played is not updated under its feet.
        val running = GameActivity.running(this)
        val next = DownloadQueue.all(this)
            .firstOrNull { canFetch(it.first, session) && !(running && Games.installed(this, it.first)) } ?: return
        request(session, next.first, next.second, anyNetwork = false)
    }

    private fun stopIfDone() {
        if (job != null) return
        val notifications = getSystemService(NotificationManager::class.java)
        held?.let {
            // It stays, to hear of the network.
            notifications.notify(ID, waitingFor(it.first, it.second))
            if (ready == null) release()
            return
        }
        if (ready != null) {
            // The download is over or paused, and what it said would be wrong now.
            notifications.notify(ID, progress(getString(R.string.preparing_windows), 0, null))
            return
        }
        release()
        stopForeground(STOP_FOREGROUND_REMOVE)
        stopSelf(lastStart)
    }

    private suspend fun getReady() {
        try {
            runInterruptible { Ready.make(this) }
        } catch (e: CancellationException) {
            throw e
        } catch (e: Exception) {
            // The next start of a game tries again, and tells the player what is wrong.
            Log.w("Deviant", "not ready", e)
        }
    }

    private suspend fun download(session: Session?, appId: Int, name: String) {
        val own = currentCoroutineContext().job
        val check = DownloadQueue.checks(this, appId)
        var state = Download(appId, name, checking = check)
        var shown = 0L
        var since = 0L
        var sinceArrived = 0L
        suspend fun install(content: ContentSource, files: List<ContentFile>, note: () -> Unit) {
            lateinit var installer: Installer
            // A game that was complete is not while its files are being changed, and what starts it changes with them.
            val changing = {
                Games.recheck(this@DownloadService, appId)
                note()
            }
            installer = Installer(this@DownloadService, content, appId, changing, verify = check) { done, total ->
                synchronized(this@DownloadService) {
                    val now = System.currentTimeMillis()
                    // Told by what comes over the net: what is only checked goes much faster.
                    val arrived = installer.arrived.get()
                    if (since == 0L && arrived > 0) {
                        since = now
                        sinceArrived = arrived
                    }
                    val left = if (since != 0L && now - since >= SETTLED && arrived > sinceArrived) {
                        (total - done) * (now - since) / (arrived - sinceArrived) / 1000
                    } else {
                        0L
                    }
                    state = state.copy(done = done, total = total, left = left)
                    if (now - shown >= 500 && job === own && held == null && current != null) {
                        shown = now
                        Downloads.publish(state)
                        getSystemService(NotificationManager::class.java).notify(ID, progress(name, appId, state))
                    }
                }
            }
            runInterruptible { installer.install(files) }
        }
        var complete = false
        try {
            if (appId < 0) {
                val content = runInterruptible { StoreContent.of(this@DownloadService, appId) }
                install(content, content.files) { content.note(this@DownloadService, appId) }
            } else {
                val signedIn = session ?: return
                runInterruptible { SteamLink(signedIn, SteamLink.loginId(this@DownloadService)) }.use { link ->
                    coroutineScope {
                        GameContent(link, this).use { content ->
                            val files = content.files(appId)
                            val programs = content.launchOptions(appId)
                            AntiCheat.save(this@DownloadService, appId, content.valveAntiCheat(appId))
                            SteamChoice.learn(this@DownloadService, link, content, appId, signedIn, files)
                            install(content, files) { Programs.save(this@DownloadService, appId, programs) }
                        }
                    }
                }
            }
            Games.restore(this, appId)
            if (appId < 0) StoreLaunch.installed(this, appId)
            Games.complete(this, appId)
            DownloadQueue.setCheck(this, appId, false)
            // Looked up now, so that no start of the game has to.
            Facts.of(this, appId)
            if (appId > 0) SteamChoice.scan(this, appId)
            Downloads.publish(null)
            onward = true
            DownloadQueue.over(this, appId)
            tell(appId, name, null)
            complete = true
        } catch (e: CancellationException) {
            // One that has made way for its own next run says nothing more.
            if (job === own && current != null) Downloads.publish(state.copy(running = false, waiting = held?.first == appId))
            throw e
        } catch (e: Exception) {
            // Steam's errors can carry addresses with tokens, so only the kind of error is kept.
            val message = when (e) {
                is NoSpaceException -> R.string.error_space
                is NotAvailableException -> if (appId < 0) R.string.error_store_not_available else R.string.error_not_available
                is StoreUnsupported -> e.words
                is StoreRefused -> R.string.error_store_refused
                is StoreBusy -> R.string.error_store_busy
                is SteamException -> if (e.refused) R.string.error_web_session else R.string.error_steam_busy
                is TimeoutException, is ExecutionException -> R.string.error_steam_busy
                is IOException -> R.string.error_network
                else -> R.string.error_download
            }
            // Wi-Fi going may break the download before Android has said that it is gone.
            if (held?.first == appId) return
            if (message == R.string.error_network && !mobile && job === own &&
                getSystemService(ConnectivityManager::class.java).isActiveNetworkMetered
            ) {
                return await(appId, name)
            }
            val missing = (e as? NoSpaceException)?.missing ?: 0
            Downloads.publish(state.copy(running = false, error = message, missingSpace = missing))
            // The next in line would fail in the same way without a network, room or a sign-in.
            onward = e is NotAvailableException || e is StoreUnsupported || e is StoreRefused ||
                e !is IOException && message != R.string.error_steam_busy
            // What passes by itself, or with a new sign-in, is taken up again when the app is next opened.
            if (message !in PASSING) {
                DownloadQueue.over(this, appId)
            }
            val said = when (message) {
                R.string.error_space -> getString(message, size(missing))
                R.string.error_web_session -> getString(R.string.session_refused)
                else -> getString(message)
            }
            tell(appId, name, said)
        }
        if (complete && Phone.canPlay) translate(appId, name)
    }

    /**
     * Has our engine for C# translate the game's code now, so that no start of it has to wait for
     * that, see [CSharp]. Not while a game runs, which needs the phone more: its start does it then.
     */
    private suspend fun translate(appId: Int, name: String) {
        translating = true
        try {
            runInterruptible {
                CSharp.prepare(this, appId, true, { said ->
                    getSystemService(NotificationManager::class.java).notify(ID, ongoing(name, appId).setContentText(said).setProgress(100, 0, true).build())
                }) { GameActivity.running(this) }
            }
        } catch (e: CancellationException) {
            throw e
        } catch (e: Exception) {
            Log.w("Deviant", "the code of $appId is translated at its start", e)
        } finally {
            translating = false
        }
    }

    /** Says that a download has ended: complete, or [failed] for that reason. */
    private fun tell(appId: Int, name: String, failed: String?) {
        val builder = Notification.Builder(this, FINISHED)
            .setSmallIcon(if (failed == null) android.R.drawable.stat_sys_download_done else android.R.drawable.stat_notify_error)
            .setContentTitle(name)
            .setContentText(failed ?: getString(R.string.download_ready))
            .setStyle(Notification.BigTextStyle().bigText(failed ?: getString(R.string.download_ready)))
            .setAutoCancel(true)
            .setContentIntent(open(this, appId, ShellActivity.SHOW))
        builder.addAction(
            if (failed == null) action(this, R.string.play, open(this, appId, ShellActivity.PLAY))
            else action(this, R.string.try_again, again(this, appId, name, anyNetwork = false)),
        )
        getSystemService(NotificationManager::class.java).notify(TAG_END, appId, builder.build())
    }

    /** Android limits how long a background download may run each day. */
    override fun onTimeout(startId: Int, fgsType: Int) {
        held = null
        onward = false
        job?.cancel()
        ready?.cancel()
        stopSelf()
    }

    override fun onDestroy() {
        getSystemService(ConnectivityManager::class.java).unregisterNetworkCallback(networks)
        scope.cancel()
        release()
        sampler?.end()
        Measure.mark(this, "download: ended")
        super.onDestroy()
    }

    private fun hold() {
        if (!wake.isHeld) wake.acquire(MAX_HOLD)
        if (!wifi.isHeld) wifi.acquire()
    }

    private fun release() {
        if (wake.isHeld) wake.release()
        if (wifi.isHeld) wifi.release()
    }

    private fun pausing() = action(
        this,
        R.string.pause,
        PendingIntent.getService(
            this,
            0,
            Intent(this, DownloadService::class.java).setAction(ACTION_PAUSE).putExtra(EXTRA_SAY, true),
            PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_UPDATE_CURRENT,
        ),
    )

    private fun ongoing(title: String, appId: Int) = Notification.Builder(this, CHANNEL)
        .setSmallIcon(android.R.drawable.stat_sys_download)
        .setContentTitle(title)
        .setOngoing(true)
        .setOnlyAlertOnce(true)
        .setContentIntent(open(this, appId, ShellActivity.SHOW))

    /** What is being done; [appId] is 0 while it is no game's download. */
    private fun progress(title: String, appId: Int, state: Download?): Notification {
        val percent = state?.permille?.div(10) ?: 0
        val builder = ongoing(title, appId).setProgress(100, percent, percent == 0)
        if (state != null && state.total > 0) builder.setContentText(progressWords(state))
        if (state?.checking == true) builder.setSubText(getString(R.string.verifying))
        if (appId != 0) builder.addAction(pausing())
        return builder.build()
    }

    private fun waitingFor(appId: Int, name: String): Notification = ongoing(name, appId)
        .setContentText(getString(R.string.download_waiting))
        .addAction(action(this, R.string.use_mobile_data, again(this, appId, name, anyNetwork = true)))
        .addAction(pausing())
        .build()

    companion object {
        private const val CHANNEL = "downloads"
        private const val FINISHED = "finished"
        private const val ID = 1
        private const val TAG_END = "end"
        private const val ACTION_PAUSE = "pause"
        private const val ACTION_READY = "ready"
        private const val ACTION_MOBILE = "mobile"
        private const val EXTRA_APP = "app"
        private const val EXTRA_NAME = "name"
        private const val EXTRA_MOBILE = "mobile"
        private const val EXTRA_FORGET = "forget"
        private const val EXTRA_RESUMABLE = "resumable"
        private const val EXTRA_SAY = "say"
        private const val MAX_HOLD = 6L * 3600 * 1000

        /** What passes by itself or with a new sign-in, after which a download is taken up again. */
        private val PASSING = setOf(
            R.string.error_network, R.string.error_steam_busy, R.string.error_web_session,
            R.string.error_store_busy, R.string.error_store_refused,
        )

        /** How long the speed is watched before it says how long the rest takes. */
        private const val SETTLED = 5000L

        private fun channels(context: Context) {
            val manager = context.getSystemService(NotificationManager::class.java)
            manager.createNotificationChannel(NotificationChannel(CHANNEL, context.getString(R.string.downloads), NotificationManager.IMPORTANCE_LOW))
            manager.createNotificationChannel(NotificationChannel(FINISHED, context.getString(R.string.download_finished), NotificationManager.IMPORTANCE_DEFAULT))
        }

        private fun open(context: Context, appId: Int, what: String) = PendingIntent.getActivity(
            context,
            appId,
            Intent(context, ShellActivity::class.java).setAction(what).putExtra(ShellActivity.EXTRA_GAME, appId)
                // Brought up over a game that is put away, not opened a second time on top of it.
                .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK or Intent.FLAG_ACTIVITY_REORDER_TO_FRONT or Intent.FLAG_ACTIVITY_SINGLE_TOP),
            PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_UPDATE_CURRENT,
        )

        private fun action(context: Context, words: Int, what: PendingIntent) =
            Notification.Action.Builder(null, context.getString(words), what).build()

        private fun again(context: Context, appId: Int, name: String, anyNetwork: Boolean) = PendingIntent.getForegroundService(
            context,
            appId,
            Intent(context, DownloadService::class.java).setAction(if (anyNetwork) ACTION_MOBILE else null)
                .putExtra(EXTRA_APP, appId).putExtra(EXTRA_NAME, name).putExtra(EXTRA_MOBILE, anyNetwork),
            PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_UPDATE_CURRENT,
        )

        /** Without [mobile] it waits for Wi-Fi where data costs. Behind a download that goes on, it waits in line. */
        fun start(context: Context, appId: Int, name: String, mobile: Boolean = false) {
            context.startForegroundService(
                Intent(context, DownloadService::class.java).putExtra(EXTRA_APP, appId).putExtra(EXTRA_NAME, name)
                    .putExtra(EXTRA_MOBILE, mobile),
            )
        }

        /** Only gets ready what any game needs, such as after an update of the app that brings another runtime. */
        fun getReady(context: Context) {
            context.startForegroundService(Intent(context, DownloadService::class.java).setAction(ACTION_READY))
        }

        /**
         * With [forget], what was downloading is no longer shown either. With [resumable] it is still
         * taken up again when the app is next opened.
         */
        fun pause(context: Context, forget: Boolean = false, resumable: Boolean = false) {
            context.startService(
                Intent(context, DownloadService::class.java).setAction(ACTION_PAUSE).putExtra(EXTRA_FORGET, forget)
                    .putExtra(EXTRA_RESUMABLE, resumable),
            )
        }

        /** Gives up the download that is shown, and goes on with the next in line. */
        fun cancel(context: Context) {
            val appId = Downloads.current?.appId ?: DownloadQueue.going(context)?.appId ?: return
            pause(context, forget = true)
            context.getSystemService(NotificationManager::class.java).cancel(TAG_END, appId)
            DownloadQueue.remove(context, appId)
            DownloadQueue.setCheck(context, appId, false)
            DownloadQueue.all(context).firstOrNull()?.let { start(context, it.first, it.second) }
        }

        /** Goes on with a download that was cut off by the end of the app's process or of the phone. */
        fun resume(context: Context) {
            if (GameActivity.running(context) && !DownloadQueue.duringGames(context)) return
            val going = DownloadQueue.going(context) ?: return
            try {
                start(context, going.appId, going.name, going.mobile)
            } catch (e: IllegalStateException) {
                // The app is no longer looked at: the next opening does it.
                Log.w("Deviant", "not allowed to go on in the background", e)
            }
        }

        /** Says that a download was cut off, with a button that goes on with it. */
        fun offerResume(context: Context) {
            val going = DownloadQueue.going(context) ?: return
            channels(context)
            context.getSystemService(NotificationManager::class.java).notify(
                TAG_END,
                going.appId,
                Notification.Builder(context, CHANNEL)
                    .setSmallIcon(android.R.drawable.stat_sys_download_done)
                    .setContentTitle(going.name)
                    .setContentText(context.getString(R.string.download_after_restart))
                    .setStyle(Notification.BigTextStyle().bigText(context.getString(R.string.download_after_restart)))
                    .setContentIntent(open(context, going.appId, ShellActivity.SHOW))
                    .addAction(action(context, R.string.resume_short, again(context, going.appId, going.name, going.mobile)))
                    .setAutoCancel(true)
                    .build(),
            )
        }

        /** Says that a download stands still while a game is played. Its next start takes this back. */
        fun sayPaused(context: Context, appId: Int, name: String) {
            channels(context)
            context.getSystemService(NotificationManager::class.java).notify(
                TAG_END,
                appId,
                Notification.Builder(context, CHANNEL)
                    .setSmallIcon(android.R.drawable.stat_sys_download_done)
                    .setContentTitle(name)
                    .setContentText(context.getString(R.string.download_held))
                    .setStyle(Notification.BigTextStyle().bigText(context.getString(R.string.download_held)))
                    .setContentIntent(open(context, appId, ShellActivity.SHOW))
                    .setAutoCancel(true)
                    .build(),
            )
        }
    }
}

/** Downloads and the line behind them go on after a restart of the phone or an update of the app. */
class DownloadBoot : BroadcastReceiver() {
    override fun onReceive(context: Context, intent: Intent) {
        when (intent.action) {
            // From Android 15 on, the news of a start of the phone may not start a service that
            // downloads. A touch of a notification may.
            Intent.ACTION_BOOT_COMPLETED ->
                if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.VANILLA_ICE_CREAM) DownloadService.offerResume(Language.wrap(context))
                else DownloadService.resume(context)
            Intent.ACTION_MY_PACKAGE_REPLACED -> DownloadService.resume(context)
        }
    }
}

/** The number of the game that runs behind the app, or null. */
fun Context.playingGame(): Int? {
    val ran = GameActivity.lastRun(this)
    if (!ran.isFile || !GameActivity.running(this)) return null
    return runCatching { ran.readText() }.getOrNull()?.substringBefore('\n')?.toIntOrNull()
}

/**
 * Downloads a game, or puts it in line behind the one that goes on, asking first what has to be
 * asked. [bytes] is what is still to come over the net, or 0 while that is not known. With [check]
 * the files that are there are read through.
 */
fun Activity.download(appId: Int, name: String, bytes: Long = 0, check: Boolean = false) {
    // A game is not updated under its own feet.
    if (playingGame() == appId) return toast(R.string.chat_game_running)
    if (Downloads.current?.let { it.busy && it.appId != appId } == true) {
        if (check) DownloadQueue.setCheck(this, appId, true)
        DownloadQueue.add(this, appId, name)
        Downloads.listener?.invoke()
        return askToNotify()
    }
    fun start(mobile: Boolean) {
        if (check) DownloadQueue.setCheck(this, appId, true)
        DownloadService.start(this, appId, name, mobile)
        askToNotify()
    }
    if (!getSystemService(ConnectivityManager::class.java).isActiveNetworkMetered) {
        start(mobile = false)
    } else {
        val question = if (bytes > 0) getString(R.string.metered_question_size, size(bytes)) else getString(R.string.metered_question)
        ask(question, R.string.download) { start(mobile = true) }
    }
}

/** At the first download it is said what the app would notify of, and then Android asks. */
private fun Activity.askToNotify() {
    if (Build.VERSION.SDK_INT < Build.VERSION_CODES.TIRAMISU) return
    if (checkSelfPermission(android.Manifest.permission.POST_NOTIFICATIONS) == PackageManager.PERMISSION_GRANTED) return
    val asked = getSharedPreferences("asked", Context.MODE_PRIVATE)
    if (asked.getBoolean("notifications", false)) return
    asked.edit().putBoolean("notifications", true).apply()
    ask(getString(R.string.notify_question), R.string.notify_allow) {
        requestPermissions(arrayOf(android.Manifest.permission.POST_NOTIFICATIONS), 0)
    }
}
