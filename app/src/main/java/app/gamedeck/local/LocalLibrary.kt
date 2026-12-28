package app.gamedeck.local

import android.content.Context
import app.gamedeck.Game
import app.gamedeck.stores.PlayLog
import org.json.JSONArray
import org.json.JSONObject
import java.io.File

/**
 * A game the player has added from files of their own. [deleted] is one whose files are gone but
 * whose saves stayed, which keeps its name for them. [warned] is one that has been started before.
 */
data class OwnGame(
    val appId: Int,
    val id: String,
    val name: String,
    val cover: String? = null,
    val kind: String = "",
    val added: Long = 0,
    val deleted: Boolean = false,
    val warned: Boolean = false,
    /** The link at the place where an installer had put the game, which leads to it now. */
    val link: String? = null,
    /** See [OwnRules.mark]. */
    val mark: List<Long> = emptyList(),
)

/**
 * The player's own games, on disk in one small file that both processes read. The file is read again
 * only when it has changed.
 */
object LocalLibrary {
    private fun file(context: Context) = File(context.filesDir, "library-local.json")

    private var shown = emptyList<OwnGame>()
    private var read = -1L to -1L

    @Synchronized
    fun all(context: Context): List<OwnGame> {
        val file = file(context)
        val now = file.lastModified() to file.length()
        if (now == read) return shown
        shown = try {
            val saved = JSONArray(file.readText())
            (0 until saved.length()).map(saved::getJSONObject).map {
                OwnGame(
                    it.getInt("number"), it.getString("id"), it.getString("name"), it.optString("cover").ifEmpty { null },
                    it.optString("kind"), it.optLong("added"), it.optBoolean("deleted"), it.optBoolean("warned"),
                    it.optString("link").ifEmpty { null },
                    it.optString("mark").split(',').mapNotNull(String::toLongOrNull),
                )
            }
        } catch (e: Exception) {
            emptyList()
        }
        read = now
        return shown
    }

    @Synchronized
    private fun write(context: Context, games: List<OwnGame>) {
        val saved = JSONArray(
            games.map {
                JSONObject().put("number", it.appId).put("id", it.id).put("name", it.name).put("cover", it.cover.orEmpty())
                    .put("kind", it.kind).put("added", it.added).put("deleted", it.deleted).put("warned", it.warned).put("link", it.link.orEmpty()).put("mark", it.mark.joinToString(","))
            },
        )
        val file = file(context)
        val whole = File(file.path + ".new")
        whole.writeText(saved.toString())
        whole.renameTo(file)
        shown = games
        read = file.lastModified() to file.length()
    }

    fun find(context: Context, appId: Int): OwnGame? = all(context).firstOrNull { it.appId == appId }

    @Synchronized
    fun put(context: Context, game: OwnGame) = write(context, all(context).filter { it.appId != game.appId } + game)

    @Synchronized
    fun change(context: Context, appId: Int, how: (OwnGame) -> OwnGame) {
        val game = find(context, appId) ?: return
        put(context, how(game))
    }

    /** The game's files are gone. Its entry stays for as long as saves of it are kept. */
    @Synchronized
    fun deleted(context: Context, appId: Int) {
        val game = find(context, appId) ?: return
        // Only the link goes: what it leads to is the game's folder, which is gone by itself.
        game.link?.let { File(it).toPath() }?.takeIf {
            // Another game installed to the same place has a link of its own there.
            java.nio.file.Files.isSymbolicLink(it) && java.nio.file.Files.readSymbolicLink(it).toFile() == app.gamedeck.Games.folder(context, appId)
        }?.let(java.nio.file.Files::delete)
        if (File(context.filesDir, "kept/$appId").isDirectory) put(context, game.copy(deleted = true, link = null))
        else {
            game.cover?.let { File(it).delete() }
            write(context, all(context).filter { it.appId != appId })
        }
    }

    /** What the library shows of a game. A cover is a file of the app's, or none. */
    fun shown(context: Context, game: OwnGame): Game {
        val played = PlayLog.read(context, game.appId)
        return Game(game.appId, game.name, played.minutes, played.last, game.cover, game.cover, game.cover)
    }

    /** The games on the phone, and the one that is being added. */
    fun games(context: Context): List<Game> =
        all(context).filter { !it.deleted }.map { shown(context, it) } +
            listOfNotNull(ImportJob.current(context)?.let { Game(OwnRules.PENDING, it.name, 0, 0) })

    fun game(context: Context, appId: Int): Game? =
        if (appId == OwnRules.PENDING) ImportJob.current(context)?.let { Game(appId, it.name, 0, 0) }
        else find(context, appId)?.takeIf { !it.deleted }?.let { shown(context, it) }

    private fun prefs(context: Context) = context.getSharedPreferences("own", Context.MODE_PRIVATE)

    /** Whether the app is to open without any account: the player chose their own games, or has some. */
    fun open(context: Context) =
        prefs(context).getBoolean("chosen", false) || all(context).any { !it.deleted } || ImportJob.current(context) != null

    fun choose(context: Context) = prefs(context).edit().putBoolean("chosen", true).apply()
}
