package app.gamedeck

import android.content.Context

/**
 * The free games and demos added to an account from the store. Steam's list of owned games names a
 * free one only once it has been played, and a demo never, so the app keeps them itself.
 */
object Claimed {
    private fun prefs(context: Context, steamId: String) = context.getSharedPreferences("claimed.$steamId", Context.MODE_PRIVATE)

    fun add(context: Context, steamId: String, game: Game) {
        prefs(context, steamId).edit().putString("${game.appId}", "${game.header.orEmpty()}\n${game.name}").apply()
    }

    fun find(context: Context, steamId: String, appId: Int): Game? =
        prefs(context, steamId).getString("$appId", null)?.let { game(appId, it) }

    /** [games] as Steam lists them, and after them those it leaves out. */
    fun merge(context: Context, steamId: String, games: List<Game>): List<Game> {
        val listed = games.mapTo(HashSet()) { it.appId }
        val rest = prefs(context, steamId).all.mapNotNull { (key, value) ->
            val appId = key.toIntOrNull()?.takeUnless { it in listed } ?: return@mapNotNull null
            (value as? String)?.let { game(appId, it) }
        }
        return games + rest
    }

    private fun game(appId: Int, kept: String) = Game(
        appId, kept.substringAfter('\n'), 0, 0, header = kept.substringBefore('\n').ifEmpty { null },
    )
}
