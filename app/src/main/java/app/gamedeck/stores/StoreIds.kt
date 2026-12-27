package app.gamedeck.stores

import android.content.Context
import org.json.JSONObject
import java.io.File
import java.io.IOException

/** Where a game comes from. [key] names it on disk, [label] on the screen. */
enum class Store(val key: String, val label: String) {
    STEAM("steam", "Steam"), EPIC("epic", "Epic"), GOG("gog", "GOG");

    /** The store's whole name, for where there is room. */
    val fullName get() = if (this == EPIC) "Epic Games Store" else label
}

/**
 * Everything on the phone goes by a game's number: folders, settings, the line of downloads,
 * notifications. A game of Steam has Steam's own, above 0; 0 is Steam's own window. A game of another
 * store gets a number below 0 here, even for Epic and odd for GOG, and keeps it for good: a number
 * is never given to a second game, so nothing that was kept under it passes to another.
 */
object StoreIds {
    fun store(appId: Int): Store = when {
        appId >= 0 -> Store.STEAM
        appId % 2 == 0 -> Store.EPIC
        else -> Store.GOG
    }

    /** By number: "store:id". Read again where a number is not found, as the other process may have written it. */
    private var known: MutableMap<Int, String>? = null
    private var numbers = HashMap<String, Int>()

    private fun file(context: Context) = File(context.filesDir, "store-ids.json")

    private fun read(context: Context): MutableMap<Int, String> {
        val file = file(context)
        val map = HashMap<Int, String>()
        if (file.isFile) {
            val saved = JSONObject(file.readText())
            for (key in saved.keys()) map[key.toInt()] = saved.getString(key)
        }
        known = map
        numbers = HashMap<String, Int>().apply { map.forEach { put(it.value, it.key) } }
        return map
    }

    /** The number of the game that [store] calls [id]; a new one for a game not seen before. */
    @Synchronized
    fun number(context: Context, store: Store, id: String): Int {
        require(store != Store.STEAM)
        val map = known ?: read(context)
        val name = "${store.key}:$id"
        numbers[name]?.let { return it }
        // Epic's are -2, -4 and on, GOG's -1, -3 and on.
        var next = if (store == Store.EPIC) -2 else -1
        while (next in map) next -= 2
        map[next] = name
        numbers[name] = next
        val saved = JSONObject()
        map.forEach { saved.put(it.key.toString(), it.value) }
        val file = file(context)
        val whole = File(file.path + ".new")
        whole.writeText(saved.toString())
        if (!whole.renameTo(file)) throw IOException("Cannot write the games' numbers")
        return next
    }

    /** What the store calls the game with this number, or null. */
    @Synchronized
    fun id(context: Context, appId: Int): String? =
        ((known ?: read(context))[appId] ?: read(context)[appId])?.substringAfter(':')
}
