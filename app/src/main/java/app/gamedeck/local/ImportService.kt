package app.gamedeck.local

import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.app.Service
import android.content.Context
import android.content.Intent
import android.net.Uri
import android.content.pm.ServiceInfo
import android.os.Handler
import android.os.IBinder
import android.os.Looper
import android.os.PowerManager
import android.os.Process
import android.os.StatFs
import android.os.SystemClock
import android.util.Log
import app.gamedeck.DownloadQueue
import app.gamedeck.Games
import app.gamedeck.Installer
import app.gamedeck.Language
import app.gamedeck.R
import app.gamedeck.ShellActivity
import app.gamedeck.WindowsRuntime
import app.gamedeck.play.GameActivity
import app.gamedeck.play.Programs
import java.io.File
import java.io.FileNotFoundException
import java.io.IOException
import java.io.OutputStream

/** How far the game that is being added has come, for the screen. Read and observed on the main thread. */
object Imports {
    private val main = Handler(Looper.getMainLooper())
    var done = 0L
        private set
    var total = 0L
        private set
    var listener: (() -> Unit)? = null

    /** The number of the game that was added last, or 0. */
    @Volatile var finished = 0

    val permille get() = if (total > 0) (done * 1000 / total).toInt().coerceIn(0, 1000) else 0

    fun publish(done: Long, total: Long) {
        main.post {
            this.done = done
            this.total = total
            listener?.invoke()
        }
    }

    fun changed() {
        main.post { listener?.invoke() }
    }
}

/** Brings the files of the game that is being added, one game at a time, in the background. */
class ImportService : Service() {
    private var worker: Thread? = null
    private var last = 0

    override fun onBind(intent: Intent?): IBinder? = null

    override fun attachBaseContext(base: Context) = super.attachBaseContext(Language.wrap(base))

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        val channels = getSystemService(NotificationManager::class.java)
        channels.createNotificationChannel(
            NotificationChannel(CHANNEL, getString(R.string.import_channel), NotificationManager.IMPORTANCE_LOW),
        )
        startForeground(NOTICE, notice(0), ServiceInfo.FOREGROUND_SERVICE_TYPE_DATA_SYNC)
        if (intent?.action == CANCEL) {
            val running = worker
            running?.interrupt()
            ImportJob.end(this) { running?.join() }
            Imports.changed()
            stopSelf(startId)
            return START_NOT_STICKY
        }
        // Each start follows the one before it, so that none is lost while another is ending.
        val before = worker
        last = startId
        worker = Thread({
            before?.join()
            work()
        }, "import").also { it.start() }
        return START_NOT_STICKY
    }

    // Android allows such work for some hours a day; what is there stays, and goes on the next time.
    override fun onTimeout(startId: Int, fgsType: Int) {
        // The page then offers to go on.
        ImportJob.current(this)?.let { ImportJob.update(this, it.copy(paused = true)) }
        worker?.interrupt()
        stopSelf()
    }

    override fun onDestroy() {
        worker?.interrupt()
        super.onDestroy()
    }

    private fun work() {
        Process.setThreadPriority(Process.THREAD_PRIORITY_BACKGROUND)
        val awake = getSystemService(PowerManager::class.java).newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "deviant:import")
        awake.acquire(LONGEST)
        val job = ImportJob.current(this)
        try {
            if (job != null && job.stage == ImportJob.Stage.COPYING && !job.paused) bring(job)
        } catch (e: Exception) {
            val interrupted = e is InterruptedException || Thread.currentThread().isInterrupted
            // The app's process is going, or Android has had enough: it goes on another time.
            if (!interrupted && job != null) {
                // Without the player's paths and names, which a report must not carry.
                Log.w("Deviant", "could not add a game: ${e.javaClass.simpleName}")
                ImportJob.update(
                    this,
                    job.copy(stage = ImportJob.Stage.FAILED, error = why(e), missing = (e as? Full)?.missing ?: 0),
                )
            }
        } finally {
            awake.release()
            Imports.changed()
            val mine = Thread.currentThread()
            Handler(Looper.getMainLooper()).post {
                if (worker === mine) stopSelf(last)
            }
        }
    }

    private class Full(val missing: Long) : IOException("Not enough space")

    private fun why(e: Exception) = when (e) {
        is Full -> ImportError.SPACE
        is TreeException -> if (e.kind == TreeException.Kind.TOO_BIG) ImportError.TOO_BIG else ImportError.UNSAFE
        is ArchiveException -> when (e.reason) {
            ArchiveException.Reason.PASSWORD -> ImportError.PASSWORD
            ArchiveException.Reason.DAMAGED -> ImportError.DAMAGED
            ArchiveException.Reason.UNSUPPORTED -> ImportError.UNSUPPORTED
            ArchiveException.Reason.TOO_BIG -> ImportError.TOO_BIG
            else -> ImportError.UNSAFE
        }
        is FileNotFoundException, is SecurityException -> ImportError.GONE
        else -> ImportError.FAILED
    }

    private fun free() = StatFs(filesDir.path).availableBytes - WindowsRuntime.missing(this)

    private fun room(needed: Long) {
        val missing = needed + Installer.SPARE - free()
        if (missing > 0) throw Full(missing)
    }

    private fun bring(job: ImportJob) {
        val root = job.files(this).apply { mkdirs() }
        val copy = Copy(root)
        when (job.kind) {
            ImportJob.FOLDER -> folder(job, copy)
            ImportJob.ARCHIVE -> archive(job, copy)
            else -> installer(job, copy)
        }
        finishCopy(job, copy)
    }

    /** The picked files of an installer, side by side as they were. */
    private fun installer(job: ImportJob, copy: Copy) {
        val check = TreeCheck()
        val files = job.sources.map { source ->
            val open = ImportSource.descriptors(this, listOf(source)).single()
            val size = open.use { it.statSize.coerceAtLeast(0) }
            FolderFile(check.add(ImportSource.title(this, source, folder = false), size, false), size) {
                if (source.scheme == "file") File(source.path!!).inputStream()
                else contentResolver.openInputStream(source) ?: throw FileNotFoundException("The file cannot be read")
            }
        }
        take(files, "", copy)
    }

    private fun folder(job: ImportJob, copy: Copy) {
        val files = ImportSource.list(this, job.sources.single())
        take(files, OwnRules.top(files.map { it.path }), copy)
    }

    private fun take(files: List<FolderFile>, top: String, copy: Copy) {
        copy.total = files.sumOf { it.size }
        room(copy.total - copy.there(files.map { it.path.removePrefix(top) to it.size }))
        val buffer = ByteArray(BUFFER)
        for (file in files) {
            val to = copy.file(file.path.removePrefix(top), file.size) ?: continue
            try {
                file.open().use { from ->
                    while (true) {
                        val count = from.read(buffer)
                        if (count < 0) break
                        to.write(buffer, 0, count)
                    }
                }
                // Only a whole file is closed, which gives it its name.
                to.close()
            } finally {
                to.abandon()
            }
        }
    }

    private fun archive(job: ImportJob, copy: Copy) {
        var open = ImportSource.descriptors(this, job.sources)
        try {
            // A source that can only be read through is first copied to where it can be read anywhere.
            if (!open.all(ImportSource::seeks)) {
                val copies = open.mapIndexed { number, source ->
                    val to = File(job.folder(this), "source$number")
                    val whole = File(to.path + ".whole")
                    if (!whole.isFile) {
                        room(source.statSize.coerceAtLeast(0))
                        copy.total = source.statSize.coerceAtLeast(0)
                        val buffer = ByteArray(BUFFER)
                        android.os.ParcelFileDescriptor.AutoCloseInputStream(source.dup()).use { from ->
                            to.outputStream().use { out ->
                                while (true) {
                                    copy.pause()
                                    val count = from.read(buffer)
                                    if (count < 0) break
                                    out.write(buffer, 0, count)
                                    copy.advance(count.toLong())
                                }
                            }
                        }
                        whole.createNewFile()
                    }
                    android.net.Uri.fromFile(to)
                }
                open.forEach { it.close() }
                open = ImportSource.descriptors(this, copies)
            }
            val volumes = IntArray(open.size) { open[it].fd }
            val cyrillic = ImportSource.cyrillic(this)
            val entries = Archives.list(volumes, cyrillic)
            if (entries.any { it.encrypted }) throw ArchiveException(ArchiveException.Reason.PASSWORD)
            val files = entries.filter { !it.directory }
            val top = OwnRules.top(files.map { it.path })
            val confirmed = files.sumOf { it.size.coerceAtLeast(0) }
            copy.begin(confirmed)
            room(confirmed - copy.there(files.map { it.path.removePrefix(top) to it.size }))
            // Where the archive does not say how much it holds, the room on the phone is the limit.
            val most = if (files.any { it.size < 0 }) (free() - Installer.SPARE).coerceAtLeast(0) else confirmed + MARGIN
            Archives.extract(volumes, cyrillic, most, object : Sink {
                override fun directory(path: String) {
                    if (path.length + 1 > top.length) File(copy.root, path.removePrefix(top)).mkdirs()
                }

                override fun file(path: String, size: Long): OutputStream? = copy.file(path.removePrefix(top), size)

                override fun failed(path: String, stream: OutputStream) = (stream as Copy.Out).abandon()
            })
        } finally {
            open.forEach { it.close() }
        }
    }

    /** The files as they are written: each under another name until it is whole. */
    private inner class Copy(val root: File) {
        var total = 0L
        private var done = 0L

        /** Counting begins anew: what follows is another copy. */
        fun begin(of: Long) {
            total = of
            done = 0
        }
        private var told = 0L
        private var looked = 0L
        val written = ArrayList<Pair<String, List<PieceHasher.Part>>>()

        /** How much of these is there from an earlier run. */
        fun there(files: List<Pair<String, Long>>) =
            files.sumOf { (path, size) -> if (File(root, path).let { it.isFile && it.length() == size }) size else 0L }

        /** Where the bytes of a file go, or null for one that is there already. */
        fun file(path: String, size: Long): Out? {
            val target = File(root, path)
            if (target.isFile && target.length() == size) {
                // Read through, for its name in the list.
                val hasher = PieceHasher()
                val buffer = ByteArray(BUFFER)
                target.inputStream().use { from ->
                    while (true) {
                        pause()
                        val count = from.read(buffer)
                        if (count < 0) break
                        hasher.add(buffer, 0, count)
                    }
                }
                written += path to hasher.parts()
                advance(size)
                return null
            }
            target.parentFile?.mkdirs()
            return Out(path, target)
        }

        inner class Out(private val path: String, private val target: File) : OutputStream() {
            private val part = File(target.path + PART)
            private val to = part.outputStream()
            private val hasher = PieceHasher()
            private var closed = false

            override fun write(b: Int) = write(byteArrayOf(b.toByte()), 0, 1)

            override fun write(data: ByteArray, from: Int, length: Int) {
                pause()
                try {
                    to.write(data, from, length)
                } catch (e: IOException) {
                    if (free() < Installer.SPARE) throw Full(total - done + Installer.SPARE - free())
                    throw e
                }
                hasher.add(data, from, length)
                advance(length.toLong())
            }

            /** Lets go of a file that did not become whole. */
            fun abandon() {
                if (!closed) to.close()
            }

            override fun close() {
                if (closed) return
                closed = true
                to.close()
                if (!part.renameTo(target)) throw IOException("Cannot keep a file")
                written += path to hasher.parts()
            }
        }

        fun advance(bytes: Long) {
            done += bytes
            val now = SystemClock.elapsedRealtime()
            if (now - told >= HALF_SECOND) {
                told = now
                Imports.publish(done, total)
                getSystemService(NotificationManager::class.java).notify(NOTICE, notice((done * 100 / total.coerceAtLeast(1)).toInt()))
            }
        }

        /** Nothing is taken from a game that is played, unless the player wants downloads to go on then. */
        fun pause() {
            if (Thread.interrupted()) throw InterruptedException()
            val now = SystemClock.elapsedRealtime()
            if (now - looked < LOOK_EVERY) return
            looked = now
            while (GameActivity.running(this@ImportService) && !DownloadQueue.duringGames(this@ImportService)) {
                Thread.sleep(LOOK_EVERY)
            }
            // Headers can lie about sizes.
            if (free() < LEAST) throw Full(total - done + Installer.SPARE - free())
        }
    }

    /** All files are there: of an installer the player is to start it, of a game it is named. */
    private fun finishCopy(job: ImportJob, copy: Copy) {
        val written = copy.written
        val sizes = written.map { it.first to File(copy.root, it.first).length() }
        val installers = Installers.candidates(sizes)
        // What holds no game but an installer is run first.
        val install = job.kind == ImportJob.INSTALLER ||
            written.none { Programs.likely(it.first) } && installers.isNotEmpty()
        if (install) {
            val found = installers.ifEmpty { sizes.filter { it.first.endsWith(".exe", ignoreCase = true) } }
            if (found.isEmpty()) {
                ImportJob.save(this, job.copy(stage = ImportJob.Stage.FAILED, error = ImportError.NO_PROGRAM))
            } else {
                ImportJob.save(this, job.copy(stage = ImportJob.Stage.INSTALL, programs = found))
            }
        } else {
            ImportJob.name(this, job, copy.root, written)?.let { ImportJob.finish(this, it) }
        }
        if (ImportJob.current(this) != null) tell()
    }

    private fun open() = PendingIntent.getActivity(
        this, 0, Intent(this, ShellActivity::class.java).putExtra(ShellActivity.EXTRA_GAME, OwnRules.PENDING),
        PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_UPDATE_CURRENT,
    )

    private fun notice(percent: Int): Notification {
        val cancel = PendingIntent.getService(
            this, 0, Intent(this, ImportService::class.java).setAction(CANCEL), PendingIntent.FLAG_IMMUTABLE,
        )
        return Notification.Builder(this, CHANNEL)
            .setSmallIcon(R.drawable.ic_download)
            .setContentTitle(ImportJob.current(this)?.name)
            .setContentText(getString(R.string.own_adding))
            .setProgress(100, percent, percent == 0)
            .setContentIntent(open())
            .setOnlyAlertOnce(true)
            .setOngoing(true)
            .addAction(Notification.Action.Builder(null, getString(android.R.string.cancel), cancel).build())
            .build()
    }

    /** The player has something to say about it. */
    private fun tell() {
        val job = ImportJob.current(this) ?: return
        getSystemService(NotificationManager::class.java).notify(
            NOTICE + 1,
            Notification.Builder(this, CHANNEL)
                .setSmallIcon(R.drawable.ic_download)
                .setContentTitle(job.name)
                .setContentText(getString(R.string.import_waits))
                .setContentIntent(open())
                .setAutoCancel(true)
                .build(),
        )
    }

    companion object {
        private const val CANCEL = "cancel"
        private const val CHANNEL = "import"
        private const val NOTICE = 0x0171
        private const val PART = ".deviant-part"
        private const val BUFFER = 1 shl 20
        private const val MARGIN = 64L shl 20
        private const val LEAST = 200L shl 20
        private const val HALF_SECOND = 500L
        private const val LOOK_EVERY = 2000L
        private const val LONGEST = 6 * 3600_000L

        fun start(context: Context) {
            context.startForegroundService(Intent(context, ImportService::class.java))
        }

        fun cancel(context: Context) {
            context.startForegroundService(Intent(context, ImportService::class.java).setAction(CANCEL))
        }

        /** Takes up what the end of the app's process cut off, and throws away what nobody will. */
        fun resume(context: Context) {
            val app = context.applicationContext
            Thread {
                ImportJob.tidy(app)
                if (ImportJob.current(app)?.stage == ImportJob.Stage.COPYING) {
                    Handler(Looper.getMainLooper()).post { runCatching { start(app) } }
                }
            }.start()
        }
    }
}
