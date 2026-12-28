package app.gamedeck.stores

import android.content.Context
import app.gamedeck.Game
import app.gamedeck.Library
import app.gamedeck.local.LocalLibrary
import app.gamedeck.stores.epic.EpicApi
import app.gamedeck.stores.gog.GogApi
import org.json.JSONArray
import org.json.JSONObject
import java.io.File

/**
 * A game a store says the account owns. [id] is what the store calls it, [extra] what else its
 * download and start need to know of it.
 */
class StoreGame(val id: String, val name: String, val cover: String?, val wide: String?, val extra: JSONObject = JSONObject())

/** The owned games of Epic and GOG, each kept on disk so that it opens at once and works offline. */
object StoreLibrary {
    private class Entry(val game: StoreGame, val appId: Int)

    private val shown = HashMap<Store, List<Entry>>()

    private fun file(context: Context, store: Store) = File(context.filesDir, "library-${store.key}.json")

    @Synchronized
    private fun entries(context: Context, store: Store): List<Entry> = shown.getOrPut(store) {
        try {
            val all = JSONArray(file(context, store).readText())
            (0 until all.length()).map(all::getJSONObject).map { saved ->
                val game = StoreGame(
                    saved.getString("id"), saved.getString("name"),
                    saved.optString("cover").ifEmpty { null }, saved.optString("wide").ifEmpty { null },
                    saved.optJSONObject("extra") ?: JSONObject(),
                )
                Entry(game, StoreIds.number(context, store, game.id))
            }
        } catch (e: Exception) {
            emptyList()
        }
    }

    private fun game(context: Context, entry: Entry): Game {
        val played = PlayLog.read(context, entry.appId)
        return Game(
            entry.appId, entry.game.name, played.minutes, played.last,
            entry.game.cover, entry.game.wide, entry.game.wide,
        )
    }

    /** The games of the stores that are connected. */
    fun cached(context: Context, store: Store): List<Game> =
        if (!StoreAccounts.connected(context, store)) emptyList() else entries(context, store).map { game(context, it) }

    fun find(context: Context, appId: Int): Game? = entry(context, appId)?.let { game(context, it) }

    /** What the store said of the game with this number. */
    fun about(context: Context, appId: Int): StoreGame? = entry(context, appId)?.game

    private fun entry(context: Context, appId: Int): Entry? {
        val store = StoreIds.store(appId)
        if (store == Store.STEAM || store == Store.LOCAL || !StoreAccounts.connected(context, store)) return null
        return entries(context, store).firstOrNull { it.appId == appId }
    }

    /** Asks the store anew. Not for the main thread. */
    fun fetch(context: Context, store: Store): List<Game> {
        val games = if (store == Store.GOG) GogApi.library(context, entries(context, store).map { it.game })
        else EpicApi.library(context, entries(context, store).map { it.game })
        val saved = JSONArray(
            games.map {
                JSONObject().put("id", it.id).put("name", it.name).put("cover", it.cover.orEmpty())
                    .put("wide", it.wide.orEmpty()).put("extra", it.extra)
            },
        )
        synchronized(this) {
            // The account may have been signed out meanwhile.
            if (!StoreAccounts.connected(context, store)) return emptyList()
            file(context, store).writeText(saved.toString())
            shown[store] = games.map { Entry(it, StoreIds.number(context, store, it.id)) }
        }
        return cached(context, store)
    }

    @Synchronized
    fun clear(context: Context, store: Store) {
        shown.remove(store)
        file(context, store).delete()
    }
}

/** The library of all the stores and the player's own games together. [steamId] is null where nobody is signed in to Steam. */
object Shelf {
    fun cached(context: Context, steamId: String?): List<Game> =
        steamId?.let { Library.cached(context, it) }.orEmpty() +
            StoreLibrary.cached(context, Store.EPIC) + StoreLibrary.cached(context, Store.GOG) +
            LocalLibrary.games(context)

    fun owned(context: Context, steamId: String?, appId: Int): Game? =
        when (StoreIds.store(appId)) {
            Store.STEAM -> steamId?.let { Library.owned(context, it, appId) }
            Store.EPIC, Store.GOG -> StoreLibrary.find(context, appId)
            Store.LOCAL -> LocalLibrary.game(context, appId)
        }
}
