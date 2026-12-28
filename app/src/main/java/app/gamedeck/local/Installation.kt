package app.gamedeck.local

import android.content.Context
import android.system.Os
import app.gamedeck.Games
import app.gamedeck.Wine
import app.gamedeck.play.Programs
import java.io.File
import java.io.IOException
import java.nio.file.Files

/** What happens around the run of an installer: looking at drive C before it, and after it. */
object Installation {
    /** Folders that are Windows' by name and still hold what is installed. */
    private val SHARED = setOf("users", "program files", "program files (x86)")

    private fun drive(context: Context) = File(Wine(context).prefix, "drive_c")

    private fun before(context: Context, job: ImportJob) = File(job.folder(context), "before")

    /** The folders where programs go, and one level into them. */
    private fun folders(drive: File): Set<String> {
        val found = HashSet<String>()
        fun under(place: String, depth: Int) {
            val folder = if (place.isEmpty()) drive else File(drive, place)
            for (one in folder.listFiles().orEmpty()) {
                if (!one.isDirectory || Files.isSymbolicLink(one.toPath())) continue
                val path = if (place.isEmpty()) one.name else "$place/${one.name}"
                found += path
                // What is Windows' own is not looked into.
                if (depth > 0 && !Installers.ofWindows(path)) under(path, depth - 1)
            }
        }
        for (place in Installers.PLACES) under(place, 1)
        return found
    }

    private fun programs(drive: File): Set<String> = drive.walkTopDown()
        .onEnter { !Files.isSymbolicLink(it.toPath()) && !(it != drive && Installers.ofWindows(it.name) && it.name.lowercase() !in SHARED) }
        .filter { it.isFile && it.name.endsWith(".exe", ignoreCase = true) }
        .map { it.relativeTo(drive).invariantSeparatorsPath }
        .toSet()

    /** Notes what is on drive C before an installer runs. Not for the main thread. */
    fun note(context: Context, job: ImportJob) {
        val drive = drive(context)
        // A game that was installed before is not to be written into through its link.
        for (game in LocalLibrary.all(context)) {
            val link = File(game.link ?: continue)
            if (Files.isSymbolicLink(link.toPath())) link.delete()
        }
        val said = folders(drive).map { "d\t$it" } + programs(drive).map { "p\t$it" }
        before(context, job).writeText(said.joinToString("\n"))
    }

    private fun noted(context: Context, job: ImportJob, kind: Char): Set<String> =
        before(context, job).readLines().filter { it.firstOrNull() == kind }.map { it.substring(2) }.toSet()

    /** Takes out of drive C what an installer that was called off has made. Not for the main thread. */
    fun undo(context: Context, job: ImportJob) {
        if (!before(context, job).isFile) return
        val drive = drive(context)
        for (folder in Installers.made(noted(context, job, 'd'), folders(drive))) delete(File(drive, folder))
        before(context, job).delete()
    }

    /** A folder and what is in it; a link in it is removed, and what it leads to stays. */
    private fun delete(folder: File) {
        if (!Files.isSymbolicLink(folder.toPath())) folder.listFiles().orEmpty().forEach(::delete)
        folder.delete()
    }

    /**
     * The folder to take for the game whose program the player has pointed at: the topmost around it
     * that the installer has made, so that nothing that was there before is taken with it.
     */
    fun folderOf(context: Context, job: ImportJob, program: String): String? {
        val folders = noted(context, job, 'd')
        val programs = noted(context, job, 'p')
        return Installers.around(program).firstOrNull { folder -> folder !in folders && programs.none { it.startsWith("$folder/") } }
    }

    private fun size(folder: File) = folder.walkTopDown().filter { it.isFile }.sumOf { it.length() }

    /**
     * Looks at what the installer has made, and takes it over or says what to ask the player. Gives
     * the program where there is nothing to ask. Not for the main thread.
     */
    fun look(context: Context, job: ImportJob): String? {
        val drive = drive(context)
        val made = Installers.made(noted(context, job, 'd'), folders(drive))
            .filter { folder -> File(drive, folder).walkTopDown().any { it.isFile && Programs.likely(it.relativeTo(File(drive, folder)).invariantSeparatorsPath) } }
        if (made.size == 1) return take(context, job, made.single())
        if (made.size > 1) {
            ImportJob.save(context, job.copy(stage = ImportJob.Stage.FOLDER, programs = made.map { it to size(File(drive, it)) }))
            return null
        }
        val new = (programs(drive) - noted(context, job, 'p')).filter(Programs::likely)
        ImportJob.save(
            context,
            if (new.isEmpty()) job.copy(stage = ImportJob.Stage.FAILED, error = ImportError.NOTHING_INSTALLED)
            else job.copy(stage = ImportJob.Stage.POINT, programs = new.map { it to File(drive, it).length() }),
        )
        return null
    }

    /**
     * Takes [folder] of drive C to be the game: names it, lists its files, and gives the program to
     * finish with where there is nothing to ask. Not for the main thread.
     */
    fun take(context: Context, job: ImportJob, folder: String): String? {
        val root = File(drive(context), folder)
        // Noted first, so that a process that ends from here on finds its way back.
        val next = job.copy(from = folder)
        ImportJob.update(context, next)
        val moved = !root.exists() && job.files(context).isDirectory
        if (!moved) {
            // The installer itself has done its work: only our copy of it goes.
            job.files(context).deleteRecursively()
            if (!root.renameTo(job.files(context))) throw IOException("Cannot take over what was installed")
        }
        val files = job.files(context)
        val written = ArrayList<Pair<String, List<PieceHasher.Part>>>()
        val buffer = ByteArray(1 shl 20)
        for (file in files.walkTopDown().onEnter { !Files.isSymbolicLink(it.toPath()) }.filter { it.isFile && !Files.isSymbolicLink(it.toPath()) }) {
            val hasher = PieceHasher()
            file.inputStream().use { from ->
                while (true) {
                    if (Thread.interrupted()) throw InterruptedException()
                    val count = from.read(buffer)
                    if (count < 0) break
                    hasher.add(buffer, 0, count)
                }
            }
            written += file.relativeTo(files).invariantSeparatorsPath to hasher.parts()
        }
        return ImportJob.name(context, next, files, written)
    }

    /** Puts back the links of the games that were installed, where their places are free. */
    fun restore(context: Context) {
        for (game in LocalLibrary.all(context)) {
            val link = File(game.link ?: continue)
            if (game.deleted || link.exists() || Files.isSymbolicLink(link.toPath())) continue
            runCatching {
                link.parentFile?.mkdirs()
                Os.symlink(Games.folder(context, game.appId).path, link.path)
            }
        }
    }

    /** A link at the place the game was installed to, so that the paths written down in Windows still lead to it. */
    fun link(context: Context, from: String, game: File): String {
        val link = File(drive(context), from)
        if (Files.isSymbolicLink(link.toPath())) link.delete()
        link.parentFile?.mkdirs()
        Os.symlink(game.path, link.path)
        return link.path
    }
}
