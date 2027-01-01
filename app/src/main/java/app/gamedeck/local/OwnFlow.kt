package app.gamedeck.local

import android.app.Activity
import android.app.ActivityManager
import android.app.ApplicationExitInfo
import android.app.AlertDialog
import android.content.Intent
import android.graphics.Bitmap
import android.graphics.ImageDecoder
import android.net.Uri
import android.os.Bundle
import android.os.StatFs
import android.view.View
import android.widget.EditText
import android.widget.TextView
import app.gamedeck.Games
import app.gamedeck.R
import app.gamedeck.WindowsRuntime
import app.gamedeck.ask
import app.gamedeck.choose
import app.gamedeck.play.GameActivity
import app.gamedeck.play.GameSettings
import app.gamedeck.playingGame
import app.gamedeck.quitFor
import app.gamedeck.showFullscreen
import app.gamedeck.size
import app.gamedeck.toast
import java.io.File
import java.util.concurrent.Executor
import kotlin.concurrent.thread

/** Why the game could not be added, and what to do about it. */
fun Activity.importError(job: ImportJob): String {
    if (job.error == ImportError.SPACE) return getString(R.string.own_error_space, size(job.missing))
    return getString(
        when (job.error) {
            ImportError.PASSWORD -> R.string.own_error_password
            ImportError.DAMAGED -> R.string.own_error_damaged
            ImportError.UNSUPPORTED -> R.string.own_error_unsupported
            ImportError.UNSAFE -> R.string.own_error_unsafe
            ImportError.NO_PROGRAM -> R.string.own_error_no_program
            ImportError.NOTHING_INSTALLED -> R.string.own_error_nothing
            ImportError.TOO_BIG -> R.string.own_error_too_big
            ImportError.GONE -> R.string.own_error_gone
            else -> R.string.own_error_failed
        },
    )
}

/**
 * The questions on the way from the player's files to a game, and what can be changed of it later.
 * [changed] is told when the list of own games is another, [added] the number of a game that is ready.
 */
class OwnFlow(
    private val activity: Activity,
    private val worker: Executor,
    private val changed: () -> Unit,
    private val added: (Int) -> Unit,
) {
    /** What is picked and not yet confirmed. Kept across a new screen. */
    private var kind: String? = null
    private var sources = emptyList<Uri>()
    private var typed: String? = null
    private var sheet: AlertDialog? = null

    private val torrents = TorrentFlow(activity) {
        changed()
        added(OwnRules.PENDING)
    }

    /** A magnet link or a .torrent file that another app handed over. */
    fun link(source: String) = torrents.open(source, ask = true)

    /** The game whose cover is being picked. */
    private var coverFor = 0

    fun save(state: Bundle) {
        state.putString(TORRENT, torrents.asked)
        state.putString(KIND, kind)
        state.putStringArray(SOURCES, sources.map(Uri::toString).toTypedArray())
        state.putString(NAME, sheet?.findViewById<EditText>(R.id.own_name)?.text?.toString() ?: typed)
        state.putInt(COVER, coverFor)
    }

    fun restore(state: Bundle) {
        coverFor = state.getInt(COVER)
        // Whose link it was is not kept: it is asked about again.
        state.getString(TORRENT)?.let { torrents.open(it, ask = true) }
        sources = state.getStringArray(SOURCES).orEmpty().map(Uri::parse)
        typed = state.getString(NAME)
        kind = state.getString(KIND)
        if (kind != null && sources.isNotEmpty()) confirm()
    }

    /** "Add game": what to add. */
    fun add() {
        val job = ImportJob.current(activity)
        if (job != null) return if (job.stage == ImportJob.Stage.COPYING) activity.toast(R.string.own_busy) else added(OwnRules.PENDING)
        val kinds = listOf(ImportJob.FOLDER, ImportJob.ARCHIVE, ImportJob.INSTALLER, ImportJob.TORRENT)
        val words = listOf(R.string.own_folder, R.string.own_archive, R.string.own_installer, R.string.own_torrent)
        val notes = listOf(R.string.own_folder_note, R.string.own_archive_note, R.string.own_installer_note, R.string.own_torrent_note)
        activity.choose(
            activity.getString(R.string.own_what),
            words.map(activity::getString),
            -1,
            notes = notes.map(activity::getString),
            icons = listOf(R.drawable.ic_library, R.drawable.ic_layers, R.drawable.ic_download, R.drawable.ic_share),
        ) { if (kinds[it] == ImportJob.TORRENT) torrent() else pick(kinds[it]) }
    }

    private fun torrent() {
        activity.choose(
            activity.getString(R.string.own_torrent),
            listOf(activity.getString(R.string.own_torrent_file), activity.getString(R.string.own_magnet)),
            -1,
        ) {
            if (it == 1) torrents.paste()
            else start(Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("*/*"), PICK_TORRENT)
        }
    }

    private fun pick(what: String) {
        val intent = if (what == ImportJob.FOLDER) {
            Intent(Intent.ACTION_OPEN_DOCUMENT_TREE)
        } else {
            // Types of archives are told badly by phones, so any file can be picked.
            Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("*/*")
                .putExtra(Intent.EXTRA_ALLOW_MULTIPLE, true)
        }
        start(intent, when (what) {
            ImportJob.FOLDER -> PICK_FOLDER
            ImportJob.ARCHIVE -> PICK_ARCHIVE
            else -> PICK_INSTALLER
        })
    }

    private fun start(intent: Intent, request: Int) {
        try {
            activity.startActivityForResult(intent, request)
        } catch (e: android.content.ActivityNotFoundException) {
            activity.toast(R.string.own_no_picker)
        }
    }

    /** Whether the answer was one of these. */
    fun picked(request: Int, result: Int, data: Intent?): Boolean {
        if (request !in PICK_FOLDER..PICK_TORRENT) return false
        if (result != Activity.RESULT_OK || data == null) return true
        val several = data.clipData?.let { clip -> (0 until clip.itemCount).map { clip.getItemAt(it).uri } }
        val found = several ?: listOfNotNull(data.data)
        if (found.isEmpty()) return true
        if (request == PICK_COVER) {
            cover(found.first())
            return true
        }
        if (request == PICK_TORRENT) {
            torrents.open(found.first().toString())
            return true
        }
        // So that a long copy goes on also after the app's process has ended.
        for (source in found) {
            runCatching { activity.contentResolver.takePersistableUriPermission(source, Intent.FLAG_GRANT_READ_URI_PERMISSION) }
        }
        kind = when (request) {
            PICK_FOLDER -> ImportJob.FOLDER
            PICK_ARCHIVE -> ImportJob.ARCHIVE
            else -> ImportJob.INSTALLER
        }
        sources = found
        typed = null
        confirm()
        return true
    }

    private class Picked(val sources: List<Uri>, val title: String, val size: Long, val packed: Boolean)

    /** Measures what was picked, then asks for the name and whether to go on. */
    private fun confirm() {
        val what = kind ?: return
        val from = sources
        val app = activity.applicationContext
        worker.execute {
            val folder = what == ImportJob.FOLDER
            val found = runCatching {
                if (what == ImportJob.INSTALLER) {
                    // The program that is run names the game, and comes first.
                    val named = from.map { it to ImportSource.title(app, it, folder = false) }
                    val setup = named.firstOrNull { it.second.endsWith(".exe", true) || it.second.endsWith(".msi", true) }
                        ?: throw ArchiveException(ArchiveException.Reason.UNSUPPORTED)
                    val size = from.sumOf { source ->
                        ImportSource.descriptors(app, listOf(source)).single().use { it.statSize.coerceAtLeast(0) }
                    }
                    return@runCatching Picked(from, setup.second, size, false)
                }
                val ordered = if (folder) from else ImportSource.order(app, from)
                val title = ImportSource.title(app, ordered.first(), folder)
                if (folder) {
                    Picked(ordered, title, ImportSource.list(app, ordered.first()).sumOf { it.size }, false)
                } else {
                    val open = ImportSource.descriptors(app, ordered)
                    try {
                        if (open.all(ImportSource::seeks)) {
                            val entries = Archives.list(IntArray(open.size) { open[it].fd }, ImportSource.cyrillic(app))
                            if (entries.any { it.encrypted }) throw ArchiveException(ArchiveException.Reason.PASSWORD)
                            Picked(ordered, title, entries.sumOf { it.size.coerceAtLeast(0) }, false)
                        } else {
                            // What is inside is seen only once it is copied.
                            Picked(ordered, title, open.sumOf { it.statSize.coerceAtLeast(0) }, true)
                        }
                    } finally {
                        open.forEach { it.close() }
                    }
                }
            }
            val free = StatFs(app.filesDir.path).availableBytes - WindowsRuntime.missing(app)
            activity.runOnUiThread {
                if (activity.isDestroyed || sources != from) return@runOnUiThread
                found.onSuccess { show(it, free) }.onFailure { refuse(it) }
            }
        }
    }

    private fun refuse(why: Throwable) {
        val installer = kind == ImportJob.INSTALLER
        forget()
        val words = when {
            installer && why is ArchiveException -> R.string.own_error_not_installer
            why is ArchiveException && why.reason == ArchiveException.Reason.PASSWORD -> R.string.own_error_password
            why is ArchiveException && why.reason == ArchiveException.Reason.DAMAGED -> R.string.own_error_damaged
            why is ArchiveException && why.reason == ArchiveException.Reason.UNSUPPORTED -> R.string.own_error_unsupported
            why is ArchiveException || why is TreeException -> R.string.own_error_unsafe
            why is java.io.FileNotFoundException || why is SecurityException -> R.string.own_error_gone
            else -> R.string.own_error_failed
        }
        AlertDialog.Builder(activity).setMessage(words).setPositiveButton(R.string.close, null).showFullscreen()
    }

    private fun forget() {
        kind = null
        sources = emptyList()
        typed = null
        sheet = null
    }

    private fun show(picked: Picked, free: Long) {
        val view = activity.layoutInflater.inflate(R.layout.own_add, null)
        val name = view.findViewById<EditText>(R.id.own_name)
        name.setText(typed ?: OwnRules.name(picked.title))
        val installer = kind == ImportJob.INSTALLER
        view.findViewById<TextView>(R.id.own_size).text = activity.getString(
            if (picked.packed) R.string.own_size_packed else R.string.own_size, activity.size(picked.size), activity.size(free.coerceAtLeast(0)),
        ) + (if (installer) "\n\n" + activity.getString(R.string.own_install_hint) else "") + "\n" + activity.getString(R.string.own_where)
        sheet = AlertDialog.Builder(activity)
            .setTitle(R.string.own_add)
            .setView(view)
            .setPositiveButton(R.string.own_add_do) { _, _ ->
                val app = activity.applicationContext
                val called = name.text.toString().trim().ifEmpty { OwnRules.name(picked.title) }
                ImportJob.create(app, kind!!, picked.sources, called)
                forget()
                ImportService.start(app)
                changed()
                added(OwnRules.PENDING)
            }
            .setNegativeButton(android.R.string.cancel) { _, _ -> forget() }
            .setOnCancelListener { forget() }
            .showFullscreen()
    }

    /** Stops a torrent where it is, or lets it go on. */
    fun pause(job: ImportJob) {
        ImportJob.save(activity, job.copy(paused = !job.paused))
        if (job.paused) ImportService.start(activity) else Imports.stop()
        changed()
    }

    /** The job waits for the player: asks what it waits for. */
    fun attend() {
        val job = ImportJob.current(activity) ?: return
        when (job.stage) {
            ImportJob.Stage.COPYING -> if (job.kind == ImportJob.TORRENT) pause(job) else {
                ImportJob.save(activity, job.copy(paused = false))
                ImportService.start(activity)
                changed()
            }
            ImportJob.Stage.FAILED -> if (job.error == ImportError.NOTHING_INSTALLED) {
                ImportJob.save(activity, job.copy(stage = ImportJob.Stage.INSTALL, error = null, programs = installers(job)))
                changed()
            } else if (job.from.isNotEmpty()) {
                // What the installer made is taken over already, and is not to be brought again.
                val moved = job.appId != 0 && !job.files(activity).isDirectory && Games.folder(activity, job.appId).isDirectory
                ImportJob.save(activity, job.copy(stage = if (moved) ImportJob.Stage.PROGRAM else ImportJob.Stage.INSTALLING, error = null))
                changed()
                if (moved) attend() else installed()
            } else {
                ImportJob.save(activity, job.copy(stage = ImportJob.Stage.COPYING, error = null))
                ImportService.start(activity)
                changed()
            }
            ImportJob.Stage.REPLACE -> {
                if (activity.playingGame() == job.appId) return activity.quitFor { attend() }
                activity.ask(activity.getString(R.string.own_replace), R.string.own_replace_do, job.name) {
                    if (job.programs.size > 1) {
                        ImportJob.save(activity, job.copy(stage = ImportJob.Stage.PROGRAM))
                        attend()
                    } else {
                        finish(job.programs.first().first)
                    }
                }
            }
            ImportJob.Stage.PROGRAM -> programs(job.programs, -1) { finish(it) }
            ImportJob.Stage.INSTALL ->
                if (job.programs.size == 1) warn(job, job.programs.single().first)
                else programs(job.programs, -1) { warn(job, it) }
            ImportJob.Stage.INSTALLING -> if (!File(job.folder(activity), ImportJob.STARTED).isFile && !GameActivity.running(activity)) {
                // It never came to run.
                ImportJob.save(activity, job.copy(stage = ImportJob.Stage.INSTALL))
                changed()
            } else {
                installed()
            }
            ImportJob.Stage.FOLDER -> activity.choose(
                activity.getString(R.string.own_which_folder),
                job.programs.map { it.first.substringAfterLast('/') },
                -1,
                notes = job.programs.map { "${it.first} · ${activity.size(it.second)}" },
            ) { which -> take(job.programs[which].first, null) }
            ImportJob.Stage.POINT -> programs(job.programs, -1, R.string.own_point) { program ->
                val folder = Installation.folderOf(activity, job, program)
                if (folder == null) activity.toast(R.string.own_error_point) else take(folder, program.removePrefix("$folder/"))
            }
        }
    }

    /** Nothing of the player's own starts before the warning, an installer too. */
    private fun warn(job: ImportJob, installer: String) {
        if (GameActivity.running(activity)) return activity.quitFor { warn(job, installer) }
        activity.ask(activity.getString(R.string.own_warning, job.name), R.string.own_install_do, job.name) {
            val app = activity.applicationContext
            worker.execute {
                val noted = runCatching {
                    Installation.note(app, job)
                    for (mark in listOf(ImportJob.STARTED, ImportJob.ENDED, ImportJob.CALLED_OFF)) File(job.folder(app), mark).delete()
                    ImportJob.save(app, job.copy(stage = ImportJob.Stage.INSTALLING))
                }.onFailure { Installation.restore(app) }
                activity.runOnUiThread {
                    if (activity.isDestroyed) return@runOnUiThread
                    if (noted.isFailure) activity.toast(R.string.own_error_failed)
                    else GameActivity.install(activity, job.name, File(job.files(app), installer))
                    changed()
                }
            }
        }
    }

    /** The installer has ended: looks at what it has made. Does nothing while it still runs. */
    fun installed() {
        val job = ImportJob.current(activity) ?: return
        if (job.stage != ImportJob.Stage.INSTALLING || looking || GameActivity.running(activity)) return
        val app = activity.applicationContext
        // What an earlier look was in the middle of goes on.
        if (job.from.isNotEmpty()) return take(job.from, null)
        // The game's process may not be there yet.
        if (!File(job.folder(app), ImportJob.STARTED).isFile) return
        if (endedByItself(job)) return lookAt(job)
        // It was quit or cut off, and only the player knows whether it had finished.
        if (question?.isShowing == true) return
        question = AlertDialog.Builder(activity)
            .setTitle(job.name)
            .setMessage(R.string.own_install_question)
            .setPositiveButton(R.string.own_install_yes) { _, _ -> lookAt(job) }
            .setNegativeButton(R.string.own_install_no) { _, _ ->
                work {
                    Installation.undo(app, job)
                    ImportJob.update(app, job.copy(stage = ImportJob.Stage.INSTALL))
                    null
                }
            }
            .showFullscreen()
    }

    private var question: AlertDialog? = null

    private fun endedByItself(job: ImportJob): Boolean {
        val folder = job.folder(activity)
        if (File(folder, ImportJob.CALLED_OFF).isFile) return false
        if (File(folder, ImportJob.ENDED).isFile) return true
        // Wine's driver ends the process itself once the desktop has closed, before anything is noted.
        val began = File(folder, ImportJob.STARTED).lastModified()
        val end = activity.getSystemService(ActivityManager::class.java).getHistoricalProcessExitReasons(null, 0, 16)
            .firstOrNull { it.processName.endsWith(":game") && it.timestamp >= began }
        return end != null && end.reason == ApplicationExitInfo.REASON_EXIT_SELF && end.status == 0
    }

    private fun lookAt(job: ImportJob) {
        val app = activity.applicationContext
        work { Installation.look(app, job) }
    }

    private fun take(folder: String, program: String?) {
        val app = activity.applicationContext
        val job = ImportJob.current(app) ?: return
        work {
            val only = Installation.take(app, job, folder)
            // What the player pointed at is the game's program, where nothing else is to be asked.
            program.takeIf { ImportJob.current(app)?.stage == ImportJob.Stage.PROGRAM } ?: only
        }
    }

    /**
     * Runs what looks at an install away from the screen; its answer is the program to finish with.
     * On a thread that goes on if the screen is made anew, as hashing a large game takes a while.
     */
    private fun work(look: () -> String?) {
        if (looking) return
        looking = true
        val app = activity.applicationContext
        thread(name = "installed") {
            val done = runCatching {
                val program = look()
                Installation.restore(app)
                val appId = ImportJob.current(app)?.appId
                if (program != null) ImportJob.finish(app, program)
                appId.takeIf { program != null }
            }
            if (done.isFailure) {
                ImportJob.current(app)?.let { ImportJob.save(app, it.copy(stage = ImportJob.Stage.FAILED, error = ImportError.FAILED)) }
                Installation.restore(app)
            }
            looking = false
            Imports.changed()
            activity.runOnUiThread {
                if (activity.isDestroyed) return@runOnUiThread
                changed()
                done.getOrNull()?.let(added)
            }
        }
    }

    private fun installers(job: ImportJob): List<Pair<String, Long>> {
        val root = job.files(activity)
        val all = root.walkTopDown().filter { it.isFile }.map { it.relativeTo(root).invariantSeparatorsPath to it.length() }.toList()
        return Installers.candidates(all).ifEmpty { all.filter { it.first.endsWith(".exe", ignoreCase = true) } }
    }

    private fun programs(found: List<Pair<String, Long>>, now: Int, title: Int = R.string.own_program, chosen: (String) -> Unit) {
        activity.choose(
            activity.getString(title),
            found.map { it.first.substringAfterLast('/') },
            now,
            notes = found.map { (path, size) ->
                listOf(path.substringBeforeLast('/', ""), activity.size(size)).filter(String::isNotEmpty).joinToString(" · ")
            },
            again = now,
        ) { chosen(found[it].first) }
    }

    private fun finish(program: String) {
        val app = activity.applicationContext
        val appId = ImportJob.current(app)?.appId ?: return
        worker.execute {
            val done = runCatching { ImportJob.finish(app, program) }
            if (done.isFailure) {
                ImportJob.current(app)?.let { ImportJob.save(app, it.copy(stage = ImportJob.Stage.FAILED, error = ImportError.FAILED)) }
            }
            activity.runOnUiThread {
                if (activity.isDestroyed) return@runOnUiThread
                changed()
                if (done.isSuccess) added(appId)
            }
        }
    }

    /** Which program of a game that is on the phone to start. */
    fun program(appId: Int, programs: List<String>, root: File) {
        val settings = GameSettings.load(activity, appId)
        val found = programs.map { it to File(root, it).length() }
        programs(found, programs.indexOf(settings.program)) { settings.copy(program = it).save(activity, appId) }
    }

    fun rename(appId: Int) {
        val game = LocalLibrary.find(activity, appId) ?: return
        val view = activity.layoutInflater.inflate(R.layout.own_add, null)
        val name = view.findViewById<EditText>(R.id.own_name)
        name.setText(game.name)
        view.findViewById<View>(R.id.own_size).visibility = View.GONE
        AlertDialog.Builder(activity)
            .setTitle(R.string.own_rename)
            .setView(view)
            .setPositiveButton(R.string.own_rename) { _, _ ->
                val called = name.text.toString().trim()
                if (called.isNotEmpty()) {
                    LocalLibrary.change(activity, appId) { it.copy(name = called) }
                    changed()
                }
            }
            .setNegativeButton(android.R.string.cancel, null)
            .showFullscreen()
    }

    fun pickCover(appId: Int) {
        coverFor = appId
        start(Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("image/*"), PICK_COVER)
    }

    /** Keeps a small copy of the picture, so that the player's own file is only read. */
    private fun cover(source: Uri) {
        val appId = coverFor
        val app = activity.applicationContext
        worker.execute {
            val done = runCatching {
                val picture = ImageDecoder.decodeBitmap(ImageDecoder.createSource(app.contentResolver, source)) { decoder, info, _ ->
                    val wide = info.size.width
                    if (wide > COVER_WIDTH) decoder.setTargetSize(COVER_WIDTH, maxOf(1, info.size.height * COVER_WIDTH / wide))
                    decoder.allocator = ImageDecoder.ALLOCATOR_SOFTWARE
                }
                // A new name each time, so that the old picture is not shown from the cache.
                val file = File(app.filesDir, "covers/$appId-${System.currentTimeMillis()}.jpg")
                file.parentFile?.mkdirs()
                file.outputStream().use { picture.compress(Bitmap.CompressFormat.JPEG, 90, it) }
                LocalLibrary.find(app, appId)?.cover?.let { File(it).delete() }
                LocalLibrary.change(app, appId) { it.copy(cover = file.path) }
            }
            activity.runOnUiThread {
                if (activity.isDestroyed) return@runOnUiThread
                if (done.isFailure) activity.toast(R.string.own_error_picture) else changed()
            }
        }
    }

    private companion object {
        /** One look at what an installer made at a time, whatever becomes of the screen. */
        @Volatile var looking = false

        const val PICK_FOLDER = 71
        const val PICK_ARCHIVE = 72
        const val PICK_INSTALLER = 73
        const val PICK_COVER = 74
        const val PICK_TORRENT = 75
        const val TORRENT = "own_torrent"
        const val COVER_WIDTH = 720
        const val KIND = "own_kind"
        const val SOURCES = "own_sources"
        const val NAME = "own_name"
        const val COVER = "own_cover"
    }
}
