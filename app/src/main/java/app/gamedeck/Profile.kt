package app.gamedeck

import android.content.Context
import java.net.HttpURLConnection
import java.net.URL

/** The account's picture and name as Steam shows them to everybody. */
object Profile {
    private fun prefs(context: Context) = context.getSharedPreferences("profile", Context.MODE_PRIVATE)

    fun address(steamId: String) = "https://steamcommunity.com/profiles/$steamId"

    fun picture(context: Context, steamId: String): String? = prefs(context).getString("picture.$steamId", null)

    fun name(context: Context, steamId: String): String? = prefs(context).getString("name.$steamId", null)

    /** Asks Steam again and keeps the answer. Not for the main thread. */
    fun fetch(context: Context, steamId: String) {
        val connection = URL(address(steamId) + "/?xml=1").openConnection() as HttpURLConnection
        connection.connectTimeout = 10_000
        connection.readTimeout = 15_000
        if (connection.responseCode != 200) return connection.disconnect()
        val page = connection.inputStream.bufferedReader().use { it.readText() }
        fun field(tag: String) = Regex("<$tag><!\\[CDATA\\[(.*?)]]></$tag>").find(page)?.groupValues?.get(1)
        val edit = prefs(context).edit()
        field("avatarFull")?.takeIf { it.startsWith("https://") }?.let { edit.putString("picture.$steamId", it) }
        field("steamID")?.takeIf { it.isNotBlank() }?.let { edit.putString("name.$steamId", it) }
        edit.apply()
    }

    fun clear(context: Context) = prefs(context).edit().clear().apply()
}
