package app.gamedeck

import android.content.Context
import app.gamedeck.light.StatsBook
import org.json.JSONArray
import org.json.JSONObject
import java.io.File
import java.io.IOException
import java.net.HttpURLConnection
import java.net.URL
import java.net.URLEncoder

/** [lastPlayed] is in Unix seconds; 0 means never or unknown. */
data class Game(
    val appId: Int,
    val name: String,
    val minutes: Int,
    val lastPlayed: Long,
    val poster: String? = null,
    val header: String? = null,
    /** A larger picture with the game's name on it, for the screen shown while it starts. */
    val splash: String? = null,
)

/** The owned games, with a copy on disk so the library opens at once and works offline. */
object Library {
    private class Shown(val steamId: String, val games: List<Game>) {
        val byNumber = games.associateBy { it.appId }
    }

    private var shown: Shown? = null

    private fun file(context: Context) = File(context.filesDir, "library.json")

    /** Read from the disk the first time, which is not for the main thread. */
    fun cached(context: Context, steamId: String): List<Game> = Claimed.merge(context, steamId, shown(context, steamId).games)

    /** The game with this number, if the account has it. */
    fun owned(context: Context, steamId: String, appId: Int): Game? =
        shown(context, steamId).byNumber[appId] ?: Claimed.find(context, steamId, appId)

    @Synchronized
    private fun shown(context: Context, steamId: String): Shown {
        shown?.takeIf { it.steamId == steamId }?.let { return it }
        val games = try {
            val saved = JSONObject(file(context).readText())
            if (saved.getString("steamid") != steamId) emptyList()
            else parse(saved.getJSONArray("games"), saved.optJSONObject("art") ?: JSONObject())
        } catch (e: Exception) {
            emptyList()
        }
        return Shown(steamId, games).also { shown = it }
    }

    @Synchronized
    private fun show(steamId: String, games: List<Game>) {
        shown = Shown(steamId, games)
    }

    /** [listed] is told when the games are saved and can be shown, while their pictures are still asked for. */
    fun fetch(context: Context, session: Session, listed: () -> Unit = {}): List<Game> {
        val token = URLEncoder.encode(WebSession.get(context, session).accessToken, "UTF-8")
        val url = "https://api.steampowered.com/IPlayerService/GetOwnedGames/v1/?access_token=$token" +
            "&steamid=${session.steamId}&include_appinfo=1&include_played_free_games=1"
        val connection = URL(url).openConnection() as HttpURLConnection
        var done = false
        val games = try {
            connection.connectTimeout = 15_000
            connection.readTimeout = 30_000
            connection.instanceFollowRedirects = false
            // Steam may take a token back before its time. The next try gets a new one.
            if (connection.responseCode == 401) WebSession.clear(context)
            // The address carries the token, so errors must not include it.
            if (connection.responseCode != 200) throw IOException("HTTP ${connection.responseCode}")
            val text = connection.inputStream.bufferedReader().use { it.readText() }
            done = true
            JSONObject(text).getJSONObject("response").optJSONArray("games") ?: JSONArray()
        } finally {
            if (!done) connection.disconnect()
        }
        val art = saved(context)?.takeIf { it.optString("steamid") == session.steamId }?.optJSONObject("art") ?: JSONObject()
        fun keep(): List<Game> {
            write(context, session.steamId, games, art)
            return parse(games, art).also { show(session.steamId, it) }
        }
        if (missingArt(games, art).isNotEmpty()) {
            keep()
            listed()
            addArt(games, art)
        }
        return Claimed.merge(context, session.steamId, keep())
    }

    /** Raised when more or better pictures are asked for, so that saved addresses are replaced. */
    private const val ART_VERSION = 2

    private fun missingArt(games: JSONArray, art: JSONObject) = (0 until games.length()).map { games.getJSONObject(it).getInt("appid") }
        .filter { (art.optJSONObject(it.toString())?.optInt("v") ?: 0) < ART_VERSION }

    /** Asks the store where the art of [games] is, for those not known yet. */
    private fun addArt(games: JSONArray, art: JSONObject) {
        for (batch in missingArt(games, art).chunked(50)) {
            try {
                readArt(batch, art)
            } catch (e: Exception) {
                return
            }
        }
    }

    private fun readArt(appIds: List<Int>, art: JSONObject) {
        val input = JSONObject()
            .put("ids", JSONArray(appIds.map { JSONObject().put("appid", it) }))
            .put("context", JSONObject().put("language", "english").put("country_code", "US"))
            .put("data_request", JSONObject().put("include_assets", true))
        val url = "https://api.steampowered.com/IStoreBrowseService/GetItems/v1/?input_json=" +
            URLEncoder.encode(input.toString(), "UTF-8")
        val connection = URL(url).openConnection() as HttpURLConnection
        var done = false
        val items = try {
            connection.connectTimeout = 10_000
            connection.readTimeout = 20_000
            if (connection.responseCode != 200) throw IOException("HTTP ${connection.responseCode}")
            val text = connection.inputStream.bufferedReader().use { it.readText() }
            done = true
            JSONObject(text).getJSONObject("response").optJSONArray("store_items") ?: JSONArray()
        } finally {
            if (!done) connection.disconnect()
        }
        // Delisted games get an empty entry, so they are not asked for again.
        for (id in appIds) art.put(id.toString(), JSONObject().put("v", ART_VERSION))
        for (i in 0 until items.length()) {
            val item = items.getJSONObject(i)
            val assets = item.optJSONObject("assets") ?: continue
            val format = assets.optString("asset_url_format")
            if (format.isEmpty()) continue
            val entry = art.optJSONObject(item.optInt("appid").toString()) ?: continue
            // The largest of each that Steam has.
            for ((key, name) in listOf("p" to "library_capsule", "h" to "header", "s" to "main_capsule")) {
                val file = assets.optString("${name}_2x").ifEmpty { assets.optString(name) }
                if (file.isNotEmpty()) entry.put(key, ART_BASE + format.replace("\${FILENAME}", file))
            }
        }
    }

    private fun saved(context: Context): JSONObject? = try {
        JSONObject(file(context).readText())
    } catch (e: Exception) {
        null
    }

    private fun write(context: Context, steamId: String, games: JSONArray, art: JSONObject) {
        // Swapped in whole: a process that ends in the middle must not leave half a library.
        StatsBook.replace(file(context), JSONObject().put("steamid", steamId).put("games", games).put("art", art).toString().toByteArray())
    }

    @Synchronized
    fun clear(context: Context) {
        shown = null
        file(context).delete()
    }

    private fun parse(array: JSONArray, art: JSONObject) = (0 until array.length()).map {
        val game = array.getJSONObject(it)
        val appId = game.getInt("appid")
        val entry = art.optJSONObject(appId.toString())
        Game(
            appId,
            game.optString("name"),
            game.optInt("playtime_forever"),
            game.optLong("rtime_last_played"),
            entry?.optString("p")?.ifEmpty { null },
            entry?.optString("h")?.ifEmpty { null },
            entry?.optString("s")?.ifEmpty { null },
        )
    }

    private const val ART_BASE = "https://shared.steamstatic.com/store_item_assets/"
}
