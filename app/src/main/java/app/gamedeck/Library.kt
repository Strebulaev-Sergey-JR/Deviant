package app.gamedeck

import android.content.Context
import org.json.JSONArray
import org.json.JSONObject
import java.io.File
import java.io.IOException
import java.net.HttpURLConnection
import java.net.URL
import java.net.URLEncoder

/** [lastPlayed] is in Unix seconds; 0 means never or unknown. */
data class Game(val appId: Int, val name: String, val minutes: Int, val lastPlayed: Long)

/** The owned games, with a copy on disk so the library opens at once and works offline. */
object Library {
    private fun file(context: Context) = File(context.filesDir, "library.json")

    fun cached(context: Context, steamId: String): List<Game> = try {
        val saved = JSONObject(file(context).readText())
        if (saved.getString("steamid") == steamId) parse(saved.getJSONArray("games")) else emptyList()
    } catch (e: Exception) {
        emptyList()
    }

    fun fetch(context: Context, session: Session): List<Game> {
        val token = URLEncoder.encode(WebSession.get(session).accessToken, "UTF-8")
        val url = "https://api.steampowered.com/IPlayerService/GetOwnedGames/v1/?access_token=$token" +
            "&steamid=${session.steamId}&include_appinfo=1&include_played_free_games=1"
        val connection = URL(url).openConnection() as HttpURLConnection
        val games = try {
            connection.connectTimeout = 15_000
            connection.readTimeout = 30_000
            connection.instanceFollowRedirects = false
            // The address carries the token, so errors must not include it.
            if (connection.responseCode != 200) throw IOException("HTTP ${connection.responseCode}")
            val text = connection.inputStream.bufferedReader().use { it.readText() }
            JSONObject(text).getJSONObject("response").optJSONArray("games") ?: JSONArray()
        } finally {
            connection.disconnect()
        }
        file(context).writeText(JSONObject().put("steamid", session.steamId).put("games", games).toString())
        return parse(games)
    }

    fun clear(context: Context) {
        file(context).delete()
    }

    private fun parse(array: JSONArray) = (0 until array.length()).map {
        val game = array.getJSONObject(it)
        Game(game.getInt("appid"), game.optString("name"), game.optInt("playtime_forever"), game.optLong("rtime_last_played"))
    }
}
