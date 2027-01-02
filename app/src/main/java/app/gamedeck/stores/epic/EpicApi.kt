package app.gamedeck.stores.epic

import android.content.Context
import app.gamedeck.stores.StoreGame
import app.gamedeck.stores.StoreHttp
import org.json.JSONArray
import org.json.JSONObject
import java.util.concurrent.Callable
import java.util.concurrent.ExecutionException
import java.util.concurrent.Executors

/** What Epic says the account owns. */
object EpicApi {
    private const val LIBRARY = "https://library-service.live.use1a.on.epicgames.com/library/api/public/items?includeMetadata=true"
    private const val CATALOG = "https://catalog-public-service-prod06.ol.epicgames.com/catalog/api/shared/namespace"

    /** What the catalog said of an item that is no game of its own, so it is not asked for again. */
    private const val NO_GAME = "none"

    /** The owned games that run on Windows. [known] spares asking again what is known of these. */
    fun library(context: Context, known: List<StoreGame>): List<StoreGame> {
        val headers = EpicAccount.headers(context)
        val records = ArrayList<JSONObject>()
        var cursor: String? = null
        // A page that fails ends it all: half a library must not take the place of the whole one.
        do {
            val reply = StoreHttp.json(LIBRARY + cursor?.let { "&cursor=${StoreHttp.encode(it)}" }.orEmpty(), headers)
            val found = reply.getJSONArray("records")
            for (i in 0 until found.length()) records += found.getJSONObject(i)
            val about = reply.optJSONObject("responseMetadata")
            val next = if (about == null || about.isNull("nextCursor")) null else about.optString("nextCursor").ifEmpty { null }
            val more = next != null && next != cursor
            cursor = next
        } while (more)

        val owned = records.filter { record ->
            val name = record.optString("appName")
            val platforms = record.optJSONArray("platform")?.let { all -> (0 until all.length()).map(all::getString) }.orEmpty()
            record.optString("namespace") != "ue" && name.isNotEmpty() && name != "1" &&
                record.optString("sandboxType") != "PRIVATE" &&
                (platforms.isEmpty() || platforms.any { it == "Windows" || it == "Win32" })
        }.distinctBy { it.getString("appName") }

        val before = known.associateBy { it.id }
        val pool = Executors.newFixedThreadPool(6)
        val found = try {
            pool.invokeAll(
                owned.map { record ->
                    Callable { before[record.getString("appName")] ?: game(headers, record) }
                },
            ).mapNotNull { it.get() }
        } catch (e: ExecutionException) {
            throw e.cause ?: e
        } finally {
            pool.shutdown()
        }
        // Additions are no games of their own: each goes with its game, whose download it is a part of.
        val (additions, games) = found.partition { it.extra.has("dlcOf") }
        for (game in games) {
            val own = additions.filter {
                it.extra.optString("dlcOf") == game.extra.optString("item") && it.extra.optString("namespace") == game.extra.optString("namespace")
            }
            game.extra.put("dlc", JSONArray(own.map { JSONObject().put("app", it.id).put("item", it.extra.optString("item")) }))
        }
        return games
    }

    private fun game(headers: Map<String, String>, record: JSONObject): StoreGame? {
        val namespace = record.getString("namespace")
        val item = record.getString("catalogItemId")
        val about = StoreHttp.json(
            "$CATALOG/${StoreHttp.encode(namespace)}/bulk/items?id=${StoreHttp.encode(item)}" +
                "&includeDLCDetails=true&includeMainGameDetails=true&country=US&locale=en-US",
            headers,
        ).optJSONObject(item) ?: return null
        if (objects(about.optJSONArray("categories")).any { it.optString("path") == "mods" }) return null
        val platforms = objects(about.optJSONArray("releaseInfo")).flatMap { release ->
            release.optJSONArray("platform")?.let { all -> (0 until all.length()).map(all::getString) }.orEmpty()
        }
        if (platforms.isNotEmpty() && platforms.none { it == "Windows" || it == "Win32" }) return null

        val main = about.optJSONObject("mainGameItem")
        if (main != null) {
            val part = JSONObject().put("namespace", namespace).put("item", item).put("dlcOf", main.optString("id"))
            return StoreGame(record.getString("appName"), about.optString("title"), null, null, part)
        }

        val attributes = about.optJSONObject("customAttributes") ?: JSONObject()
        val values = attributes.keys().asSequence().associate {
            it.lowercase() to attributes.optJSONObject(it)?.optString("value").orEmpty()
        }
        val images = objects(about.optJSONArray("keyImages")).associate { it.optString("type") to it.optString("url").replace(" ", "%20") }
        fun image(vararg types: String) = types.firstNotNullOfOrNull { images[it]?.takeIf { url -> url.startsWith("https://") } }
        val extra = JSONObject()
            .put("namespace", namespace).put("item", item)
            // Games of EA and Ubisoft start only through their launchers.
            .put(
                "launcher",
                values["thirdpartymanagedapp"].orEmpty().isNotEmpty() || values["thirdpartymanagedprovider"].orEmpty().isNotEmpty() ||
                    values["partnerlinktype"].orEmpty().isNotEmpty(),
            )
            .put("offline", !values["canrunoffline"].equals("false", ignoreCase = true))
            .put("token", values["ownershiptoken"].equals("true", ignoreCase = true))
            .put("arguments", values["additionalcommandline"].orEmpty())
        return StoreGame(
            record.getString("appName"), about.optString("title").ifEmpty { record.optString("sandboxName") },
            image("DieselGameBoxTall", "Thumbnail"), image("DieselGameBox", "Thumbnail"), extra,
        )
    }

    private fun objects(all: JSONArray?) = if (all == null) emptyList() else (0 until all.length()).map(all::getJSONObject)
}
