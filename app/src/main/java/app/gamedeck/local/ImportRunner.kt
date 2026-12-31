package app.gamedeck.local

import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.content.Context
import android.content.ContextWrapper
import android.content.Intent
import android.net.ConnectivityManager
import android.net.Uri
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

/** Brings the files of the game that is being added. [show] puts up the notice of how far it is. */
internal class ImportRunner(base: Context, private val show: (Notification) -> Unit) : ContextWrapper(Language.wrap(base)) {
    /** The work of one start, on the thread that calls. Ends early when that thread is interrupted. */
    fun run() {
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
        }
    }

    private class Full(val missing: Long) : IOException("Not enough space")

    private fun why(e: Exception) = when (e) {
        is Full -> ImportError.SPACE
        is TorrentException -> when (e.kind) {
            TorrentException.Kind.NO_SPACE -> ImportError.SPACE
            TorrentException.Kind.UNSAFE, TorrentException.Kind.TOO_BIG -> ImportError.UNSAFE
            TorrentException.Kind.BAD_INPUT -> ImportError.DAMAGED
            else -> ImportError.FAILED
        }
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
            ImportJob.TORRENT -> torrent(job, copy)
            else -> installer(job, copy)
        }
        finishCopy(job, copy)
    }

    /** Loads a torrent's chosen files, and then does with them what is done with a folder of them. */
    private fun torrent(job: ImportJob, copy: Copy) {
        val folder = job.folder(this)
        val loaded = File(folder, "loaded")
        if (!loaded.isFile) {
            load(job, copy.root)
            loaded.createNewFile()
        }
        unpackOrTake(job, copy)
    }

    private fun load(job: ImportJob, into: File) {
        val folder = job.folder(this)
        val content = Torrents.restore(File(folder, ImportJob.CONTENT).readBytes())
        val chosen = File(folder, ImportJob.CHOSEN).readText().split(',').map(String::toInt).toSet()
        room(job.size - into.walkTopDown().filter { it.isFile }.sumOf { it.length() })
        val download = TorrentDownload(content, into, chosen, File(folder, ImportJob.RESUME))
        val connectivity = getSystemService(ConnectivityManager::class.java)
        try {
            while (true) {
                val now = download.progress
                if (now.state == TorrentState.FINISHED) break
                if (now.state == TorrentState.FAILED) throw TorrentException(now.error ?: TorrentException.Kind.FAILED)
                // Not over data that costs unless the player allowed it, and nothing beside a game.
                val costs = !job.mobile && connectivity.isActiveNetworkMetered
                val hold = costs || GameActivity.running(this) && !DownloadQueue.duringGames(this)
                if (hold && now.state != TorrentState.STOPPED) download.pause()
                if (!hold && now.state == TorrentState.STOPPED) download.start()
                Imports.publish(now.done, now.total, now.speed.toLong(), costs)
                show(notice((now.done * 100 / now.total.coerceAtLeast(1)).toInt()))
                if (free() < LEAST) throw Full(now.total - now.done + Installer.SPARE - free())
                Thread.sleep(HALF_SECOND)
            }
        } finally {
            // What is there is noted down also when this thread was told to stop.
            val interrupted = Thread.interrupted()
            download.pause()
            if (interrupted) Thread.currentThread().interrupt()
        }
    }

    /** An archive with no program beside it is unpacked; anything else is the game's folder. */
    private fun unpackOrTake(job: ImportJob, copy: Copy) {
        val packed = File(job.folder(this), "packed")
        // A process that ended in the middle of leaving out the torrent's own folder.
        val aside = File(job.folder(this), "aside")
        if (aside.isDirectory) {
            copy.root.deleteRecursively()
            if (!aside.renameTo(copy.root)) throw IOException("Cannot move the files")
        }
        fun files(root: File) = root.walkTopDown().filter { it.isFile }.toList()
        if (!packed.isDirectory) {
            val found = files(copy.root)
            val program = found.any { it.extension.lowercase() in setOf("exe", "msi") }
            val first = found.filter { FIRST_VOLUME.containsMatchIn(it.name) && !LATER_PART.containsMatchIn(it.name) }
            if (!program && first.size == 1) {
                if (!copy.root.renameTo(packed)) throw IOException("Cannot move the archive")
                copy.root.mkdirs()
            }
        }
        if (packed.isDirectory) {
            val volumes = files(packed).filter { VOLUME.containsMatchIn(it.name) }.map(Uri::fromFile)
            archive(job.copy(sources = ImportSource.order(this, volumes)), copy)
            // Out of the way in one step: a half deleted archive must not be taken for the game's again.
            val done = File(job.folder(this), "unpacked")
            if (!packed.renameTo(done)) throw IOException("Cannot move the archive")
            done.deleteRecursively()
            return
        }
        // The one folder that a torrent usually holds everything in is left out.
        val top = OwnRules.top(files(copy.root).map { it.relativeTo(copy.root).invariantSeparatorsPath })
        if (top.isNotEmpty()) {
            if (!File(copy.root, top).renameTo(aside) || !copy.root.deleteRecursively() || !aside.renameTo(copy.root)) {
                throw IOException("Cannot move the files")
            }
        }
        take(ImportSource.list(this, Uri.fromFile(copy.root)), "", copy)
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
                        copy.begin(source.statSize.coerceAtLeast(0))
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
                    Uri.fromFile(to)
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
                show(notice((done * 100 / total.coerceAtLeast(1)).toInt()))
            }
        }

        /** Nothing is taken from a game that is played, unless the player wants downloads to go on then. */
        fun pause() {
            if (Thread.interrupted()) throw InterruptedException()
            val now = SystemClock.elapsedRealtime()
            if (now - looked < LOOK_EVERY) return
            looked = now
            while (GameActivity.running(this@ImportRunner) && !DownloadQueue.duringGames(this@ImportRunner)) {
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
                ImportJob.update(this, job.copy(stage = ImportJob.Stage.FAILED, error = ImportError.NO_PROGRAM))
            } else {
                ImportJob.update(this, job.copy(stage = ImportJob.Stage.INSTALL, programs = found))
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

    fun notice(percent: Int): Notification {
        val cancel = PendingIntent.getBroadcast(this, 0, Intent(this, ImportCancel::class.java), PendingIntent.FLAG_IMMUTABLE)
        return Notification.Builder(this, ImportService.CHANNEL)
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
            ImportService.NOTICE + 1,
            Notification.Builder(this, ImportService.CHANNEL)
                .setSmallIcon(R.drawable.ic_download)
                .setContentTitle(job.name)
                .setContentText(getString(R.string.import_waits))
                .setContentIntent(open())
                .setAutoCancel(true)
                .build(),
        )
    }

    companion object {
        private const val PART = ".deviant-part"
        private val FIRST_VOLUME = Regex("(?i)\\.(zip|7z|rar|001)$")
        private val LATER_PART = Regex("(?i)\\.part0*([2-9]|[1-9]\\d+)\\.rar$")
        private val VOLUME = Regex("(?i)\\.(zip|7z|rar|r\\d\\d|\\d{3})$")
        private const val BUFFER = 1 shl 20
        private const val MARGIN = 64L shl 20
        private const val LEAST = 200L shl 20
        private const val HALF_SECOND = 500L
        private const val LOOK_EVERY = 2000L
        private const val LONGEST = 6 * 3600_000L
    }
}
