package app.gamedeck.local

import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.Service
import android.app.job.JobInfo
import android.app.job.JobParameters
import android.app.job.JobScheduler
import android.app.job.JobService
import android.content.BroadcastReceiver
import android.content.ComponentName
import android.content.Context
import android.content.Intent
import android.content.pm.ServiceInfo
import android.net.NetworkRequest
import android.net.NetworkCapabilities
import android.os.Build
import android.os.Handler
import android.os.IBinder
import android.os.Looper
import app.gamedeck.R

/**
 * The one game that is being added: how far it has come, for the screen, and the thread that brings
 * it. The screen's part is read and observed on the main thread.
 */
object Imports {
    private val main = Handler(Looper.getMainLooper())
    var done = 0L
        private set
    var total = 0L
        private set

    /** Of a torrent: bytes a second, and whether it waits for Wi-Fi. */
    var speed = 0L
        private set
    var waiting = false
        private set
    var listener: (() -> Unit)? = null

    /** The number of the game that was added last, or 0. */
    @Volatile var finished = 0

    val permille get() = if (total > 0) (done * 1000 / total).toInt().coerceIn(0, 1000) else 0

    fun publish(done: Long, total: Long, speed: Long = 0, waiting: Boolean = false) {
        main.post {
            this.done = done
            this.total = total
            this.speed = speed
            this.waiting = waiting
            listener?.invoke()
        }
    }

    fun changed() {
        main.post { listener?.invoke() }
    }

    /** The threads that work or are still ending, the latest last. */
    private val workers = ArrayList<Thread>()
    private val stopped = HashSet<Thread>()

    /**
     * Brings the job's files on a thread of its own, after any before it has ended. [ended] is told
     * on the main thread, unless another has been started meanwhile.
     */
    @Synchronized
    internal fun work(runner: ImportRunner, ended: () -> Unit) {
        workers.removeAll { !it.isAlive }
        stopped.retainAll(workers.toSet())
        val before = workers.toList()
        val mine = Thread({
            try {
                // One that was told to stop writes its last first.
                before.forEach { it.join() }
                runner.run()
            } catch (e: InterruptedException) {
                // Stopped while it waited.
            }
            changed()
        }, "import")
        workers += mine
        mine.start()
        Thread {
            runCatching { mine.join() }
            main.post { if (latest(mine)) ended() }
        }.start()
    }

    @Synchronized
    private fun latest(thread: Thread) = workers.lastOrNull() === thread

    @Synchronized
    fun running() = workers.lastOrNull()?.let { it.isAlive && it !in stopped } == true

    /** Stops the work, which goes on where it was with the next [ImportService.start]. */
    @Synchronized
    fun stop() {
        stopped += workers
        workers.forEach { it.interrupt() }
    }

    /** Calls the job off, with what there is of its files. */
    @Synchronized
    fun cancel(context: Context) {
        val all = workers.toList()
        stop()
        ImportJob.end(context) { all.forEach { it.join() } }
        changed()
        context.getSystemService(JobScheduler::class.java).cancel(ImportService.NOTICE)
    }
}

/** The notice's button. */
class ImportCancel : BroadcastReceiver() {
    override fun onReceive(context: Context, intent: Intent) = Imports.cancel(context)
}

/** Copies and unpacks what the player adds, and before Android 14 also loads a torrent. */
class ImportService : Service() {
    override fun onBind(intent: Intent?): IBinder? = null

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        channel(this)
        val manager = getSystemService(NotificationManager::class.java)
        val runner = ImportRunner(this) { manager.notify(NOTICE, it) }
        try {
            startForeground(NOTICE, runner.notice(0), ServiceInfo.FOREGROUND_SERVICE_TYPE_DATA_SYNC)
        } catch (e: IllegalStateException) {
            // Android gives no more time today: the page offers to go on.
            hold(this)
            stopSelf()
            return START_NOT_STICKY
        }
        if (!Imports.running()) Imports.work(runner) { stopSelf() }
        return START_NOT_STICKY
    }

    // Android allows such work for some hours a day; what is there stays, and goes on the next time.
    override fun onTimeout(startId: Int, fgsType: Int) {
        hold(this)
        Imports.stop()
        stopSelf()
    }

    companion object {
        const val CHANNEL = "import"
        const val NOTICE = 0x0171

        /** Marks the job as stopped until the player lets it go on. */
        fun hold(context: Context) {
            ImportJob.current(context)?.let { ImportJob.update(context, it.copy(paused = true)) }
            Imports.changed()
        }

        fun channel(context: Context) = context.getSystemService(NotificationManager::class.java).createNotificationChannel(
            NotificationChannel(CHANNEL, context.getString(R.string.import_channel), NotificationManager.IMPORTANCE_LOW),
        )

        /** To be called while the app is on screen. */
        fun start(context: Context) {
            val job = ImportJob.current(context) ?: return
            if (job.kind == ImportJob.TORRENT && Build.VERSION.SDK_INT >= Build.VERSION_CODES.UPSIDE_DOWN_CAKE) {
                if (Imports.running()) return
                // A transfer that the player asked for is not cut off after some hours.
                val network = NetworkRequest.Builder().addCapability(NetworkCapabilities.NET_CAPABILITY_INTERNET)
                if (!job.mobile) network.addCapability(NetworkCapabilities.NET_CAPABILITY_NOT_METERED)
                val scheduled = context.getSystemService(JobScheduler::class.java).schedule(
                    JobInfo.Builder(NOTICE, ComponentName(context, ImportTransfer::class.java))
                        .setUserInitiated(true)
                        .setRequiredNetwork(network.build())
                        .setEstimatedNetworkBytes(job.size.coerceAtLeast(1), JobInfo.NETWORK_BYTES_UNKNOWN.toLong())
                        .build(),
                )
                if (scheduled != JobScheduler.RESULT_SUCCESS) hold(context)
            } else {
                context.startForegroundService(Intent(context, ImportService::class.java))
            }
        }

        /** Takes up what the end of the app's process cut off, and throws away what nobody will. */
        fun resume(context: Context) {
            val app = context.applicationContext
            Thread {
                ImportJob.tidy(app)
                val job = ImportJob.current(app)
                if (job?.stage == ImportJob.Stage.COPYING && !job.paused) {
                    Handler(Looper.getMainLooper()).post { runCatching { start(app) } }
                }
            }.start()
        }
    }
}

/** A torrent being loaded, from Android 14 on. */
class ImportTransfer : JobService() {
    override fun onStartJob(params: JobParameters): Boolean {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.UPSIDE_DOWN_CAKE) return false
        ImportService.channel(this)
        fun show(notice: Notification) =
            setNotification(params, ImportService.NOTICE, notice, JOB_END_NOTIFICATION_POLICY_REMOVE)
        val runner = ImportRunner(this, ::show)
        show(runner.notice(0))
        Imports.work(runner) { jobFinished(params, false) }
        return true
    }

    override fun onStopJob(params: JobParameters): Boolean {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S && params.stopReason == JobParameters.STOP_REASON_USER) {
            ImportService.hold(this)
        }
        Imports.stop()
        // What the player stopped stays stopped until they ask again.
        return Build.VERSION.SDK_INT < Build.VERSION_CODES.S || params.stopReason != JobParameters.STOP_REASON_USER
    }
}
