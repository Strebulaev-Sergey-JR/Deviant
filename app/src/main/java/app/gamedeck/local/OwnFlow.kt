package app.gamedeck.local

import android.app.Activity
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
import app.gamedeck.R
import app.gamedeck.WindowsRuntime
import app.gamedeck.ask
import app.gamedeck.choose
import app.gamedeck.play.GameSettings
import app.gamedeck.playingGame
import app.gamedeck.showFullscreen
import app.gamedeck.size
import app.gamedeck.toast
import java.io.File
import java.util.concurrent.Executor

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

    /** The game whose cover is being picked. */
    private var coverFor = 0

    fun save(state: Bundle) {
        state.putString(KIND, kind)
        state.putStringArray(SOURCES, sources.map(Uri::toString).toTypedArray())
        state.putString(NAME, sheet?.findViewById<EditText>(R.id.own_name)?.text?.toString() ?: typed)
        state.putInt(COVER, coverFor)
    }

    fun restore(state: Bundle) {
        coverFor = state.getInt(COVER)
        sources = state.getStringArray(SOURCES).orEmpty().map(Uri::parse)
        typed = state.getString(NAME)
        kind = state.getString(KIND)
        if (kind != null && sources.isNotEmpty()) confirm()
    }

    /** "Add game": what to add. */
    fun add() {
        val job = ImportJob.current(activity)
        if (job != null) return if (job.stage == ImportJob.Stage.COPYING) activity.toast(R.string.own_busy) else added(OwnRules.PENDING)
        val kinds = listOf(ImportJob.FOLDER, ImportJob.ARCHIVE)
        activity.choose(
            activity.getString(R.string.own_what),
            listOf(activity.getString(R.string.own_folder), activity.getString(R.string.own_archive)),
            -1,
            notes = listOf(activity.getString(R.string.own_folder_note), activity.getString(R.string.own_archive_note)),
        ) { pick(kinds[it]) }
    }

    private fun pick(what: String) {
        val intent = if (what == ImportJob.FOLDER) {
            Intent(Intent.ACTION_OPEN_DOCUMENT_TREE)
        } else {
            // Types of archives are told badly by phones, so any file can be picked.
            Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("*/*")
                .putExtra(Intent.EXTRA_ALLOW_MULTIPLE, true)
        }
        start(intent, if (what == ImportJob.FOLDER) PICK_FOLDER else PICK_ARCHIVE)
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
        if (request != PICK_FOLDER && request != PICK_ARCHIVE && request != PICK_COVER) return false
        if (result != Activity.RESULT_OK || data == null) return true
        val several = data.clipData?.let { clip -> (0 until clip.itemCount).map { clip.getItemAt(it).uri } }
        val found = several ?: listOfNotNull(data.data)
        if (found.isEmpty()) return true
        if (request == PICK_COVER) {
            cover(found.first())
            return true
        }
        // So that a long copy goes on also after the app's process has ended.
        for (source in found) {
            runCatching { activity.contentResolver.takePersistableUriPermission(source, Intent.FLAG_GRANT_READ_URI_PERMISSION) }
        }
        kind = if (request == PICK_FOLDER) ImportJob.FOLDER else ImportJob.ARCHIVE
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
        forget()
        val words = when {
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
        view.findViewById<TextView>(R.id.own_size).text = activity.getString(
            if (picked.packed) R.string.own_size_packed else R.string.own_size, activity.size(picked.size), activity.size(free.coerceAtLeast(0)),
        ) + "\n" + activity.getString(R.string.own_where)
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

    /** The job waits for the player: asks what it waits for. */
    fun attend() {
        val job = ImportJob.current(activity) ?: return
        when (job.stage) {
            ImportJob.Stage.COPYING -> {
                ImportJob.save(activity, job.copy(paused = false))
                ImportService.start(activity)
                changed()
            }
            ImportJob.Stage.FAILED -> {
                ImportJob.save(activity, job.copy(stage = ImportJob.Stage.COPYING, error = null))
                ImportService.start(activity)
                changed()
            }
            ImportJob.Stage.REPLACE -> {
                if (activity.playingGame() == job.appId) return activity.toast(R.string.chat_game_running)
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
        }
    }

    private fun programs(found: List<Pair<String, Long>>, now: Int, chosen: (String) -> Unit) {
        activity.choose(
            activity.getString(R.string.own_program),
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
        const val PICK_FOLDER = 71
        const val PICK_ARCHIVE = 72
        const val PICK_COVER = 73
        const val COVER_WIDTH = 720
        const val KIND = "own_kind"
        const val SOURCES = "own_sources"
        const val NAME = "own_name"
        const val COVER = "own_cover"
    }
}
