package app.gamedeck.local

import android.content.Context
import android.content.Intent
import android.net.Uri
import app.gamedeck.Games
import app.gamedeck.Listed
import app.gamedeck.Listing
import app.gamedeck.Piece
import app.gamedeck.play.Facts
import app.gamedeck.play.GameActivity
import app.gamedeck.play.LaunchOption
import app.gamedeck.play.Programs
import app.gamedeck.stores.Store
import app.gamedeck.stores.StoreIds
import org.json.JSONArray
import org.json.JSONObject
import java.io.File
import java.io.IOException
import java.util.UUID
import kotlin.random.Random

/** Why a game could not be added. */
enum class ImportError { SPACE, PASSWORD, DAMAGED, UNSUPPORTED, UNSAFE, TOO_BIG, NO_PROGRAM, NOTHING_INSTALLED, GONE, FAILED }

/**
 * The one game that is being added, written down so that it goes on where the app's process ended.
 * Its files are put together in a folder of their own and become a game's only once all are there.
 */
data class ImportJob(
    /** The name of its folder under files/import. */
    val key: String,
    /** [FOLDER] or [ARCHIVE]. */
    val kind: String,
    /** The folder, or the archive with its further parts, in order. */
    val sources: List<Uri>,
    val name: String,
    val stage: Stage = Stage.COPYING,
    val error: ImportError? = null,
    /** With [ImportError.SPACE], how much room is missing. */
    val missing: Long = 0,
    /** Of a torrent: stopped by the player, allowed over mobile data, and the size of what was chosen. */
    val paused: Boolean = false,
    val mobile: Boolean = false,
    val size: Long = 0,
    /** Where what an installer made has been taken from, under drive C, or nothing. */
    val from: String = "",
    /**
     * Once the files are there: the game's number, and what the player may be asked to choose from,
     * the programs that could be the game, or installers, or folders.
     */
    val appId: Int = 0,
    val id: String = "",
    val programs: List<Pair<String, Long>> = emptyList(),
    /** See [OwnRules.mark]. */
    val mark: List<Long> = emptyList(),
) {
    enum class Stage {
        /** The files are being brought. */
        COPYING,
        /** They are there, and the player is to say which program is the game. */
        PROGRAM,
        /** The files of an installer are there, and the player is to start it. */
        INSTALL,
        /** The installer runs, or has ended and what it made is not looked at yet. */
        INSTALLING,
        /** It has made more than one folder, and the player is to say which is the game's. */
        FOLDER,
        /** It has made no folder that tells, and the player is to point at the program. */
        POINT,
        /** A game with this number is on the phone already, and the player is to say whether to replace it. */
        REPLACE,
        FAILED,
    }

    fun folder(context: Context) = File(root(context), key)
    fun files(context: Context) = File(folder(context), "files")

    /** The list of the files, until it becomes the game's. */
    fun list(context: Context) = File(folder(context), "list")

    companion object {
        private val slow = Any()

        const val FOLDER = "folder"
        const val ARCHIVE = "archive"
        /** A setup program or an .msi, with the files that lie beside it. */
        const val INSTALLER = "installer"
        /** A torrent: its job's folder holds what it is made of and which files are wanted. */
        const val TORRENT = "torrent"

        /** The names of those in the job's folder, and of what notes how far the loading is. */
        const val CONTENT = "content"
        const val CHOSEN = "chosen"
        const val RESUME = "resume"

        /** A file in the job's folder that says the installer was called off. */
        const val CALLED_OFF = "called-off"
        /** Ones that say the installer has come to run, and that it has ended by itself. */
        const val STARTED = "started"
        const val ENDED = "ended"

        fun root(context: Context) = File(context.filesDir, "import")
        private fun file(context: Context) = File(root(context), "job.json")

        @Synchronized
        fun current(context: Context): ImportJob? = try {
            val file = file(context)
            if (!file.isFile) null else JSONObject(file.readText()).let { saved ->
                val sources = saved.getJSONArray("sources")
                val programs = saved.getJSONArray("programs")
                ImportJob(
                    saved.getString("key"), saved.getString("kind"),
                    List(sources.length()) { Uri.parse(sources.getString(it)) }, saved.getString("name"),
                    Stage.valueOf(saved.getString("stage")),
                    saved.optString("error").ifEmpty { null }?.let(ImportError::valueOf), saved.optLong("missing"),
                    saved.optBoolean("paused"), saved.optBoolean("mobile"), saved.optLong("size"),
                    saved.optString("from"), saved.optInt("number"), saved.optString("id"),
                    List(programs.length()) { programs.getJSONObject(it).let { one -> one.getString("path") to one.getLong("size") } },
                    saved.optString("mark").split(',').mapNotNull(String::toLongOrNull),
                )
            }
        } catch (e: Exception) {
            null
        }

        @Synchronized
        fun save(context: Context, job: ImportJob) {
            val saved = JSONObject().put("key", job.key).put("kind", job.kind)
                .put("sources", JSONArray(job.sources.map(Uri::toString))).put("name", job.name)
                .put("stage", job.stage.name).put("error", job.error?.name.orEmpty()).put("missing", job.missing)
                .put("number", job.appId).put("id", job.id).put("from", job.from).put("mark", job.mark.joinToString(","))
                .put("paused", job.paused).put("mobile", job.mobile).put("size", job.size)
                .put("programs", JSONArray(job.programs.map { JSONObject().put("path", it.first).put("size", it.second) }))
            val file = file(context)
            file.parentFile?.mkdirs()
            val whole = File(file.path + ".new")
            whole.writeText(saved.toString())
            if (!whole.renameTo(file)) throw IOException("Cannot write down the import")
        }

        fun create(context: Context, kind: String, sources: List<Uri>, name: String): ImportJob =
            ImportJob(UUID.randomUUID().toString(), kind, sources, name).also { save(context, it) }

        /** Writes down how far a job has come, unless it has been called off meanwhile. */
        @Synchronized
        fun update(context: Context, job: ImportJob) {
            if (current(context)?.key == job.key) save(context, job)
        }

        /**
         * Forgets the job. Whatever of its files is still in its folder is deleted on a thread of its
         * own, once [after] has returned: gigabytes take a while.
         */
        fun end(context: Context, after: () -> Unit = {}) {
            val job = forget(context) ?: return
            Thread {
                after()
                // What an installer that was called off has made would stay on drive C for good.
                // Not under a running installer; under a game, what was noted when it started is safe to take out.
                if (job.from.isEmpty() && (Installation.sealed(context, job) || !GameActivity.running(context))) {
                    runCatching { Installation.undo(context, job) }
                }
                job.folder(context).deleteRecursively()
                // A game that was only half moved into its place.
                if (job.appId != 0 && !Games.installed(context, job.appId) && LocalLibrary.find(context, job.appId) == null) {
                    Games.folder(context, job.appId).deleteRecursively()
                    Games.list(context, job.appId).delete()
                }
            }.start()
        }

        @Synchronized
        private fun forget(context: Context): ImportJob? {
            val job = current(context)
            file(context).delete()
            // Links that were put aside while an installer ran.
            Installation.restore(context)
            if (job != null) {
                for (source in job.sources) {
                    runCatching { context.contentResolver.releasePersistableUriPermission(source, Intent.FLAG_GRANT_READ_URI_PERMISSION) }
                }
            }
            return job
        }

        /** What a crash has left, of jobs that nobody will take up again. Not for the main thread. */
        fun tidy(context: Context) = synchronized(slow) {
            val key = current(context)?.key
            root(context).listFiles().orEmpty().filter { it.isDirectory && it.name != key }.forEach { it.deleteRecursively() }
        }

        /** Writes the list of the files, by which saves are told from what was added. */
        fun writeList(to: File, root: File, files: List<Pair<String, List<PieceHasher.Part>>>) {
            Listing(
                Random.nextLong(),
                files.map { (path, parts) ->
                    val at = File(root, path)
                    Listed(path, at.length(), at.lastModified(), parts.map { Piece(it.id, it.offset, it.size, it.size, 0) })
                },
            ).write(to)
        }

        /**
         * All files of the game lie in [root]: finds its programs, gives it its number and says in the
         * job what is to be asked of the player. Gives the program where there is nothing to ask, to
         * [finish] with. Null also where no program is there at all, which the job then says.
         */
        fun name(context: Context, job: ImportJob, root: File, written: List<Pair<String, List<PieceHasher.Part>>>): String? {
            val likely = written.map { it.first }.filter(Programs::likely)
                .ifEmpty { written.map { it.first }.filter { it.endsWith(".exe", ignoreCase = true) } }
            if (likely.isEmpty()) {
                update(context, job.copy(stage = Stage.FAILED, error = ImportError.NO_PROGRAM))
                return null
            }
            val sized = likely.map { it to File(root, it).length() }
            val programs = OwnRules.rank(job.name, sized)
            // The likeliest program names the game, whatever the player calls it and says the program is.
            val parts = written.first { it.first == OwnRules.rank("", sized).first().first }.second
            val id = java.security.MessageDigest.getInstance("SHA-1").run {
                parts.forEach { update(it.id) }
                digest().joinToString("") { "%02x".format(it) }
            }
            val mark = OwnRules.mark(written.map { it.first to File(root, it.first).length() })
            val appId = number(context, id, mark)
            writeList(job.list(context), root, written)
            val next = job.copy(appId = appId, id = id, programs = programs, mark = mark)
            val there = Games.folder(context, appId).exists()
            update(context, next.copy(stage = if (there) Stage.REPLACE else Stage.PROGRAM))
            return programs.first().first.takeIf { !there && programs.size == 1 }
        }

        /**
         * The number a job's game is to have: the same game added again gets the same one, and
         * another game with the same main program one of its own.
         */
        fun number(context: Context, id: String, mark: List<Long>): Int {
            var name = id
            var next = 1
            while (true) {
                val number = StoreIds.number(context, Store.LOCAL, name)
                val known = LocalLibrary.find(context, number)
                if (known == null || OwnRules.alike(known.mark, mark)) return number
                name = "$id-${++next}"
            }
        }

        /**
         * Makes the job's files the game's, which starts with [program]. What an earlier copy of it
         * has saved is kept and put back. Not for the main thread.
         */
        fun finish(context: Context, program: String) = synchronized(slow) {
            val job = current(context) ?: return
            val appId = job.appId
            val folder = Games.folder(context, appId)
            val files = job.files(context)
            // Ended in the middle of this before: the files are the game's already.
            if (files.isDirectory) {
                if (folder.exists()) Games.delete(context, appId, keep = true, replaced = true)
                folder.parentFile?.mkdirs()
                if (!files.renameTo(folder)) throw IOException("Cannot move the game into its place")
            }
            val list = job.list(context)
            if (list.isFile && !list.renameTo(Games.list(context, appId))) throw IOException("Cannot keep the list of files")
            // Where an installer put it, it is found by the paths it has written down.
            val link = if (job.from.isEmpty()) null else Installation.link(context, job.from, folder)
            Programs.save(context, appId, listOf(LaunchOption(program, "", "", "default", "windows", "", "", "")))
            val before = LocalLibrary.find(context, appId)
            LocalLibrary.put(
                context,
                OwnGame(appId, job.id, job.name, before?.cover, job.kind, System.currentTimeMillis() / 1000, link = link, mark = job.mark),
            )
            Games.restore(context, appId)
            Games.complete(context, appId)
            Facts.of(context, appId)
            end(context)
            Imports.finished = appId
            Imports.changed()
        }
    }
}
