package app.gamedeck.play

import android.content.Context
import app.gamedeck.ContentFile
import app.gamedeck.GameContent
import app.gamedeck.Games
import app.gamedeck.Memory
import app.gamedeck.Mods
import app.gamedeck.Session
import app.gamedeck.SessionStore
import app.gamedeck.SteamLink
import app.gamedeck.light.Needs
import org.json.JSONArray
import org.json.JSONObject
import java.io.File
import java.io.IOException
import java.util.concurrent.ExecutionException
import java.util.concurrent.TimeoutException

/**
 * Which Steam a game gets: Deviant's own light one where that can say everything the game asks, and
 * Valve's client for all others. The app finds out by itself, and a game that turns out to need more
 * gets Valve's from its next start on.
 */
object SteamChoice {
    private fun file(context: Context, appId: Int) = File(context.filesDir, "games/$appId.steam")

    /** What is known of a game, as long as the app is the one that found it out: the next may know more. */
    private fun known(context: Context, appId: Int): JSONObject? = try {
        file(context, appId).takeIf { it.isFile }?.let { JSONObject(it.readText()) }?.takeIf { it.optLong("version") == version(context) }
    } catch (e: Exception) {
        null
    }

    private fun version(context: Context) = context.packageManager.getPackageInfo(context.packageName, 0).longVersionCode

    /** Reads the game's programs once, when it has been downloaded or before its first start. */
    fun scan(context: Context, appId: Int): Boolean {
        val game = Games.folder(context, appId)
        val versions = context.assets.open("steam/versions.txt").bufferedReader().useLines { lines -> lines.filter { it.isNotEmpty() }.toSet() }
        val why = when {
            SteamClient.lockedOrOwn(game) -> "Valve's lock or client"
            AntiCheat.found(context, appId) != null -> "an anti-cheat"
            else -> Needs.unknown(game, versions).joinToString()
        }
        save(context, appId, JSONObject().put("version", version(context)).put("why", why))
        return why.isEmpty()
    }

    /** Asks Steam, while it is there for the download, for what a start would otherwise have to wait for. */
    fun learn(context: Context, link: SteamLink, content: GameContent, appId: Int, session: Session, files: List<ContentFile>) = try {
        SteamFacts.learn(context, link, content, appId, files.map { it.depot.id }.distinct())
        SteamFacts.askLicence(context, link, appId, session.steamId.toLong())
    } catch (e: IOException) {
        // It is asked again at the first start.
        null
    } catch (e: TimeoutException) {
        null
    } catch (e: ExecutionException) {
        null
    }

    /** Whether the light one will do, as far as the game's files and its earlier starts tell. */
    fun light(context: Context, appId: Int): Boolean {
        val known = known(context, appId) ?: return scan(context, appId)
        // Where there is little memory, a phone went off under a large game with Valve's client beside
        // it: there a game keeps the light one also where it asked for more, at the cost of playing
        // with others.
        return known.optString("why").isEmpty() && (known.strings("missed").isEmpty() || Memory.little(context))
    }

    private fun alone(context: Context, appId: Int) = File(context.filesDir, "games/$appId.alone")

    /**
     * Whether to ask before a start which Steam a game gets: one played with others, on a phone whose
     * memory is too little for Valve's client to be chosen by itself. Not for the main thread.
     */
    fun asks(context: Context, appId: Int): Boolean {
        if (appId <= 0 || !Memory.little(context) || alone(context, appId).isFile) return false
        val settings = GameSettings.load(context, appId)
        if (!settings.steam || settings.fullSteam || !Facts.of(context, appId).steam || Mods.loaded(context, appId)) return false
        return SteamFacts.load(context, appId)?.withOthers == true ||
            known(context, appId)?.strings("missed")?.any { Needs.critical(it) } == true
    }

    /** The player plays this game without others, and is not asked again. */
    fun playsAlone(context: Context, appId: Int) {
        alone(context, appId).writeText("")
    }

    /** Whether any game on the phone has to have Valve's client. Of one that is not all there nobody knows. */
    fun needsClient(context: Context): Boolean {
        val games = Games.onPhone(context)
        if (games.partial.isNotEmpty()) return true
        val session = SessionStore(context).load()
        // Those of other stores never have Valve's client.
        return games.complete.filter { it > 0 }.any { appId ->
            val settings = GameSettings.load(context, appId)
            settings.steam && Facts.of(context, appId).steam &&
                !(session != null && Parts.choose(context, appId).steam && LightSteam.fits(context, session, appId))
        }
    }

    /** The game asked for [what], and there was no true answer to give. */
    @Synchronized
    fun missed(context: Context, appId: Int, what: String) {
        val known = known(context, appId) ?: return
        val all = known.strings("missed")
        if (what in all) return
        save(context, appId, known.put("missed", JSONArray(all + what)))
    }

    private fun save(context: Context, appId: Int, all: JSONObject) = try {
        file(context, appId).apply { parentFile?.mkdirs() }.writeText(all.toString())
    } catch (e: IOException) {
        // It is found out again at the next start.
    }

    /** Why a game has Valve's client, for a report, or nothing. */
    fun why(context: Context, appId: Int): String =
        known(context, appId)?.let { (listOf(it.optString("why")) + it.strings("missed")).filter(String::isNotEmpty).joinToString() }.orEmpty()

    fun forget(context: Context, appId: Int) {
        file(context, appId).delete()
        // Of versions before this one.
        File(context.filesDir, "games/$appId.calls").delete()
        SteamFacts.forget(context, appId)
    }
}
