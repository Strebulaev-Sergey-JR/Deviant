package app.gamedeck.play

import android.content.Context
import app.gamedeck.Games
import org.json.JSONArray
import org.json.JSONObject
import java.io.File
import java.io.IOException
import java.nio.file.FileVisitResult
import java.nio.file.Files
import java.nio.file.Path
import java.nio.file.SimpleFileVisitor
import java.nio.file.attribute.BasicFileAttributes

/**
 * What the app has to know of a game's files before it starts it. A large game has tens of
 * thousands of them, so they are looked through once, after the download, and what came of that is kept.
 */
class Facts(
    /** The anti-cheat whose files it carries. */
    val guard: String?,
    /** Whether it has anything to say to Steam, see [SteamClient.wants]. */
    val steam: Boolean,
    /** Whether its threads count on the order in which memory changes, see [Programs.needsOrder]. */
    val order: Boolean,
    /** Every program that could be the game, the biggest first. */
    val programs: List<String>,
    /** The protection of discs it carries, see [DiscProtection]. */
    val disc: String?,
) {
    companion object {
        private fun file(context: Context, appId: Int) = File(context.filesDir, "games/$appId.look")

        /** Not for the main thread. A game that is not complete is looked through each time. */
        fun of(context: Context, appId: Int): Facts {
            val completed = Games.completed(context, appId)
            if (completed != 0L) read(file(context, appId), completed)?.let { return it }
            val facts = look(Games.folder(context, appId))
            if (completed != 0L) {
                file(context, appId).writeText(
                    JSONObject().put("version", VERSION).put("completed", completed).put("guard", facts.guard).put("steam", facts.steam)
                        .put("order", facts.order).put("programs", JSONArray(facts.programs)).put("disc", facts.disc).toString(),
                )
            }
            return facts
        }

        private fun read(file: File, completed: Long): Facts? = try {
            val json = JSONObject(file.readText())
            if (json.getInt("version") != VERSION || json.getLong("completed") != completed) null else {
                val programs = json.getJSONArray("programs")
                Facts(
                    if (json.has("guard")) json.getString("guard") else null,
                    json.getBoolean("steam"), json.getBoolean("order"), List(programs.length(), programs::getString),
                    if (json.has("disc")) json.getString("disc") else null,
                )
            }
        } catch (e: Exception) {
            null
        }

        private fun look(root: File): Facts {
            var guard: String? = null
            var steam = false
            var order = false
            var disc: String? = null
            val programs = ArrayList<Pair<String, Long>>()
            if (root.isDirectory) Files.walkFileTree(root.toPath(), object : SimpleFileVisitor<Path>() {
                override fun preVisitDirectory(folder: Path, about: BasicFileAttributes): FileVisitResult {
                    if (guard == null) guard = AntiCheat.named(folder.fileName.toString())
                    return FileVisitResult.CONTINUE
                }

                override fun visitFile(at: Path, about: BasicFileAttributes): FileVisitResult {
                    val path = root.toPath().relativize(at).toString()
                    val name = at.fileName.toString()
                    if (guard == null) guard = AntiCheat.named(name)
                    if (!order) order = Programs.needsOrder(path)
                    if (disc == null) disc = DiscProtection.named(name)
                    if (Programs.likely(path)) {
                        programs += path to about.size()
                        if (disc == null) disc = DiscProtection.inside(at.toFile())
                    }
                    if (!steam) steam = SteamClient.wants(at.toFile())
                    return FileVisitResult.CONTINUE
                }

                override fun visitFileFailed(at: Path, why: IOException) = FileVisitResult.CONTINUE
            })
            return Facts(guard, steam, order, programs.sortedByDescending { it.second }.map { it.first }, disc)
        }

        /** Raise when any of them is found in another way. */
        private const val VERSION = 3
    }
}
