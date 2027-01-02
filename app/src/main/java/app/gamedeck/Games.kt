package app.gamedeck

import app.gamedeck.local.LocalLibrary
import app.gamedeck.local.OwnRules
import android.content.Context
import app.gamedeck.light.SaveSync
import app.gamedeck.play.InstallScripts
import app.gamedeck.play.Parts
import app.gamedeck.play.SteamAccount
import app.gamedeck.play.SteamChoice
import java.io.File

/** Where games live: internal storage, the fastest the phone has for a game to read from. */
object Games {
    fun folder(context: Context, appId: Int) = File(context.filesDir, "games/$appId")

    /** The list of its files as they were last downloaded. */
    fun list(context: Context, appId: Int) = File(context.filesDir, "games/$appId.files")

    private fun marker(context: Context, appId: Int) = File(context.filesDir, "games/$appId.done")

    fun installed(context: Context, appId: Int) = marker(context, appId).exists()

    /** The games that can be played right now, and those whose download was started and not finished. */
    data class OnPhone(val complete: Set<Int>, val partial: Set<Int>)

    /** All of them, in one look at the disk. */
    fun onPhone(context: Context): OnPhone {
        val names = File(context.filesDir, "games").list().orEmpty()
        val complete = names.filter { it.endsWith(".done") }.mapNotNull { it.removeSuffix(".done").toIntOrNull() }.toSet()
        return OnPhone(complete, names.mapNotNull { it.toIntOrNull() }.toSet() - complete)
    }

    /** True when a download was started and not finished. */
    fun partial(context: Context, appId: Int) = !installed(context, appId) && folder(context, appId).exists()

    fun complete(context: Context, appId: Int) = marker(context, appId).writeText("")

    /** Installers that came with a game and are not needed: Wine has what they would install. */
    fun dropInstallers(context: Context, appId: Int) {
        folder(context, appId).listFiles().orEmpty()
            .filter { "${it.name}/".equals(GameContent.INSTALLERS, ignoreCase = true) }
            .flatMap { it.listFiles().orEmpty().toList() }
            .filter { !InstallScripts.needed("_commonredist/${it.name}/") }.forEach { it.deleteRecursively() }
    }

    /** When its files were last complete, or 0 if they are not. */
    fun completed(context: Context, appId: Int) = marker(context, appId).lastModified()

    /** Forgets that a game is complete, so the next download compares its files with Steam's current ones. */
    fun recheck(context: Context, appId: Int) {
        marker(context, appId).delete()
    }

    /** Where what a deleted game had saved in its own folder waits for the game to come back. */
    private fun kept(context: Context, appId: Int) = File(context.filesDir, "kept/$appId")

    /** What deleting a game frees, and how much it has saved or changed in its folder, which can be kept. */
    class Removal(val freed: Long, val own: Long)

    /** Not for the main thread. */
    fun weigh(context: Context, appId: Int): Removal {
        val all = listOf(folder(context, appId), File(context.filesDir, "shaders/$appId"))
            .sumOf { top -> top.walkTopDown().filter { it.isFile }.sumOf { it.length() } }
        val own = own(context, appId).sumOf { it.file.length() }
        return Removal(all - own, own)
    }

    /** A file the game has made, or changed since it was downloaded: then [was] tells what it was. */
    private class Own(val path: String, val file: File, val was: String)

    private fun own(context: Context, appId: Int): List<Own> {
        val folder = folder(context, appId)
        val list = list(context, appId)
        val done = Listing.read(list)?.files
        val next = Listing.read(File(list.path + ".next"))?.files
        // Without a list there is no telling the game's saves from what was downloaded.
        if (done == null && next == null) return emptyList()
        val listed = (done.orEmpty() + next.orEmpty()).mapTo(HashSet()) { it.path.lowercase() }
        val finished = done.orEmpty().associateBy { it.path.lowercase() }
        return folder.walkTopDown().filter { it.isFile }.mapNotNull { file ->
            val path = file.relativeTo(folder).invariantSeparatorsPath
            val name = path.lowercase()
            // Programs and their libraries are never a save.
            if (NOT_SAVES.any(name::endsWith) || name.startsWith(GameContent.INSTALLERS)) return@mapNotNull null
            if (name !in listed) return@mapNotNull Own(path, file, "")
            // While an update is half done, a changed file may be the update's doing.
            val was = finished[name]?.takeIf { next == null && (it.size != file.length() || it.changed != file.lastModified()) }
            was?.let { Own(path, file, digest(it.pieces)) }
        }.toList()
    }

    /** One name for what a file is made of. */
    private fun digest(pieces: List<Piece>): String {
        val all = ByteArray(pieces.size * Listing.ID)
        pieces.forEachIndexed { i, piece -> piece.id.copyInto(all, i * Listing.ID) }
        return SaveSync.sha(all)
    }

    private fun notes(context: Context, appId: Int) = kept(context, appId).let { File(it, "files") to File(it, "from") }

    private fun from(notes: File): Map<String, String> =
        if (!notes.isFile) emptyMap() else notes.readLines().associate { it.substringAfter('\t') to it.substringBefore('\t') }

    private fun putBy(context: Context, appId: Int) {
        val own = own(context, appId)
        if (own.isEmpty()) return
        val (files, notes) = notes(context, appId)
        val from = HashMap(from(notes))
        for (one in own) {
            val target = File(files, one.path)
            target.parentFile?.mkdirs()
            if (!one.file.renameTo(target)) one.file.copyTo(target, overwrite = true)
            from[one.path] = one.was
        }
        notes.writeText(from.entries.joinToString("") { "${it.value}\t${it.key}\n" })
    }

    /**
     * Puts back what was kept when the game was deleted, once its download is complete. A file that
     * Steam has changed in the meantime stays as Steam has it now.
     */
    fun restore(context: Context, appId: Int) {
        val (files, notes) = notes(context, appId)
        if (!files.isDirectory) return
        val folder = folder(context, appId)
        val listed = Listing.read(list(context, appId))?.files.orEmpty().associateBy { it.path.lowercase() }
        val from = from(notes)
        for (file in files.walkTopDown().filter { it.isFile }) {
            val path = file.relativeTo(files).invariantSeparatorsPath
            val now = listed[path.lowercase()]
            val target = File(folder, now?.path ?: path)
            val was = from[path].orEmpty()
            val right = if (was.isEmpty()) now == null && !target.exists() else now != null && digest(now.pieces) == was
            if (!right) continue
            target.parentFile?.mkdirs()
            if (!file.renameTo(target)) file.copyTo(target, overwrite = true)
        }
        kept(context, appId).deleteRecursively()
    }

    /** The games that are deleted and whose saves stayed, with the room these take. Not for the main thread. */
    fun keptSaves(context: Context): List<Pair<Int, Long>> =
        File(context.filesDir, "kept").listFiles().orEmpty().mapNotNull { folder ->
            val appId = folder.name.toIntOrNull() ?: return@mapNotNull null
            val bytes = File(folder, "files").walkTopDown().filter { it.isFile }.sumOf { it.length() }
            if (bytes > 0) appId to bytes else null
        }.sortedByDescending { it.second }

    fun dropKept(context: Context, appId: Int) {
        kept(context, appId).deleteRecursively()
        if (OwnRules.own(appId) && LocalLibrary.find(context, appId)?.deleted == true) LocalLibrary.deleted(context, appId)
    }

    /** With [keep], what the game saved in its own folder stays on the phone and comes back with the next download. */
    fun delete(context: Context, appId: Int, keep: Boolean = true, replaced: Boolean = false) {
        // A copy that another takes the place of keeps its mods. Otherwise they go first, and are not
        // taken for what the game has saved.
        if (!replaced) Mods.forget(context, appId)
        if (keep) putBy(context, appId) else kept(context, appId).deleteRecursively()
        // Saves that Steam brought to its cloud from the game's folder must not count as removed by the game.
        SteamAccount.root(context).listFiles().orEmpty().forEach { SaveSync.forget(File(it, "$appId/saves"), "%gameinstall%") }
        marker(context, appId).delete()
        // The list of its files, what is known of them, and how they are started.
        File(context.filesDir, "games").listFiles().orEmpty().filter { it.isFile && it.name.startsWith("$appId.") }.forEach { it.delete() }
        DownloadQueue.setCheck(context, appId, false)
        Parts.forget(context, appId)
        // One that another copy of it takes the place of keeps its entry, and with it its cover.
        if (OwnRules.own(appId) && !replaced) LocalLibrary.deleted(context, appId)
        SteamChoice.forget(context, appId)
        Wine.forget(context, appId)
        CSharp.forget(context, appId)
        folder(context, appId).deleteRecursively()
    }

    private val NOT_SAVES = listOf(".exe", ".dll", Installer.FRESH)
}
