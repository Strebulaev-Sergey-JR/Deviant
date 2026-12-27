package app.gamedeck.stores.gog

import android.content.Context
import app.gamedeck.stores.StoreGame
import app.gamedeck.stores.StoreHttp
import org.json.JSONObject
import java.io.IOException
import java.util.concurrent.Callable
import java.util.concurrent.ExecutionException
import java.util.concurrent.Executors

/** What GOG says the account owns. */
object GogApi {
    private const val LIBRARY = "https://embed.gog.com/account/getFilteredProducts?mediaType=1&page="

    /** The owned games with a version for Windows. [known] spares asking again for the pictures of these. */
    fun library(context: Context, known: List<StoreGame>): List<StoreGame> {
        val headers = GogAccount.headers(context) + ("X-Requested-With" to "XMLHttpRequest")
        val products = ArrayList<JSONObject>()
        var page = 1
        do {
            val answer = StoreHttp.get("$LIBRARY$page", headers)
            // Without a sign-in that counts this answers with a page of the website.
            if (answer.firstOrNull()?.toInt() != '{'.code) throw IOException("GOG did not send the library")
            val reply = JSONObject(String(answer))
            val found = reply.getJSONArray("products")
            for (i in 0 until found.length()) products += found.getJSONObject(i)
        } while (page++ < reply.optInt("totalPages", 1))
        val owned = products.filter { it.optBoolean("isGame", true) && it.optJSONObject("worksOn")?.optBoolean("Windows") == true }
        val before = known.associateBy { it.id }
        val pool = Executors.newFixedThreadPool(6)
        try {
            return pool.invokeAll(owned.map { product -> Callable { game(product, before[product.get("id").toString()]) } })
                .map { it.get() }
        } catch (e: ExecutionException) {
            throw e.cause ?: e
        } finally {
            pool.shutdown()
        }
    }

    private fun game(product: JSONObject, before: StoreGame?): StoreGame {
        val id = product.get("id").toString()
        // The one picture the list has is wide, and its address has no size and no kind.
        val image = product.optString("image")
        val wide = if (image.startsWith("//")) "https:${image}_392.jpg" else null
        val cover = before?.cover ?: runCatching { cover(id) }.getOrNull()
        return StoreGame(id, product.getString("title"), cover, wide)
    }

    private fun cover(id: String): String? {
        val answer = StoreHttp.ask("https://gamesdb.gog.com/platforms/gog/external_releases/$id")
        if (answer.code != 200) return null
        val format = JSONObject(answer.text).optJSONObject("game")?.optJSONObject("vertical_cover")?.optString("url_format")
        return format?.takeIf { it.startsWith("https://") }
            ?.replace("{formatter}", "_glx_vertical_cover")?.replace("{ext}", "webp")
    }
}
