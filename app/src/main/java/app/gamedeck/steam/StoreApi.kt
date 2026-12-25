package app.gamedeck.steam

import android.content.Context
import android.webkit.CookieManager
import app.gamedeck.Session
import app.gamedeck.SteamWeb
import app.gamedeck.WebSession
import org.json.JSONArray
import org.json.JSONObject
import java.io.IOException
import java.net.HttpURLConnection
import java.net.URL
import java.net.URLEncoder
import java.text.NumberFormat
import java.util.Currency
import java.util.Locale

/** A game as a list shows it. Prices are written the way they are read; null where Steam names none. */
data class Item(
    val appId: Int,
    val name: String,
    val image: String?,
    val price: String? = null,
    val original: String? = null,
    val discount: Int = 0,
    val free: Boolean = false,
    val review: String? = null,
)

class Shelf(val name: String, val items: List<Item>)

class Product(
    val item: Item,
    val about: String,
    val screenshots: List<Pair<String, String>>,
    val developers: String,
    val publishers: String,
    val released: String,
    val genres: String,
    val requirements: String,
)

/**
 * The store's data, for screens of the app's own. What anybody can see is asked without an account;
 * the wishlist is the account's. Not for the main thread.
 */
class StoreApi(private val context: Context, private val session: Session) {
    private val locale: Locale get() = context.resources.configuration.locales[0]

    /** What Steam calls the app's language. */
    private val language: String
        get() = when (locale.language) {
            "ru" -> "russian"
            "uk" -> "ukrainian"
            "de" -> "german"
            "es" -> "spanish"
            "fr" -> "french"
            "pl" -> "polish"
            "pt" -> "brazilian"
            "tr" -> "turkish"
            "zh" -> "schinese"
            "ja" -> "japanese"
            "ko" -> "koreana"
            else -> "english"
        }

    /** The country whose prices the account sees; the phone's, while Steam has not said. */
    private fun country(): String {
        val prefs = context.getSharedPreferences("store", Context.MODE_PRIVATE)
        prefs.getString("country.${session.steamId}", null)?.let { return it }
        val asked = runCatching {
            val token = encode(WebSession.get(context, session).accessToken)
            val input = encode(JSONObject().put("steamid", session.steamId).toString())
            JSONObject(read("$API/IUserAccountService/GetUserCountry/v1/?access_token=$token", "input_json=$input"))
                .getJSONObject("response").getString("country")
        }.getOrNull()?.takeIf { it.length == 2 }
        if (asked != null) prefs.edit().putString("country.${session.steamId}", asked).apply()
        return asked ?: locale.country.takeIf { it.length == 2 } ?: "US"
    }

    /** The shelves of the store's front page, named by Steam. */
    fun front(): List<Shelf> {
        val reply = JSONObject(read("$STORE/api/featuredcategories?l=$language&cc=${country()}"))
        val shelves = listOf("specials", "top_sellers", "new_releases", "coming_soon")
        val adult = adult(shelves.flatMap { reply.optJSONObject(it)?.optJSONArray("items").objects() }.map { it.optInt("id") })
        return shelves.mapNotNull { key ->
            val shelf = reply.optJSONObject(key) ?: return@mapNotNull null
            val items = shelf.optJSONArray("items").objects().mapNotNull(::featured).distinctBy { it.appId }
                .filterNot { it.appId in adult }
            if (items.isEmpty()) null else Shelf(shelf.optString("name"), items)
        }
    }

    /** Which of [appIds] Steam marks as sexual: nobody asked to see them on the front page. */
    private fun adult(appIds: List<Int>): Set<Int> = appIds.filter { it != 0 }.distinct().chunked(50).flatMap { batch ->
        val input = JSONObject()
            .put("ids", JSONArray(batch.map { JSONObject().put("appid", it) }))
            .put("context", query())
        val reply = JSONObject(read("$API/IStoreBrowseService/GetItems/v1/?input_json=${encode(input.toString())}"))
        reply.getJSONObject("response").optJSONArray("store_items").objects().filter { game ->
            val marks = game.optJSONArray("content_descriptorids")
            // 3 is for adults only, 4 is frequent nudity or sex; 1, some nudity, is in many a great game.
            marks != null && (0 until marks.length()).any { marks.optInt(it) == 3 || marks.optInt(it) == 4 }
        }.map { it.optInt("appid") }
    }.toSet()

    private fun featured(game: JSONObject): Item? {
        val id = game.optInt("id")
        // Hardware and packages are sold on the shelves too, and have no page of a game.
        if (id == 0 || game.optInt("type") != 0) return null
        val currency = game.optString("currency")
        val final = game.optLong("final_price", -1)
        val discount = game.optInt("discount_percent")
        return Item(
            id,
            game.optString("name"),
            game.optString("header_image").ifEmpty { null },
            price = if (final > 0) money(final, currency) else null,
            original = if (discount > 0) money(game.optLong("original_price"), currency) else null,
            discount = discount,
        )
    }

    private fun money(cents: Long, currency: String): String = try {
        NumberFormat.getCurrencyInstance(locale).apply { this.currency = Currency.getInstance(currency) }.format(cents / 100.0)
    } catch (e: IllegalArgumentException) {
        "${cents / 100.0} $currency"
    }

    private fun query() = JSONObject().put("language", language).put("country_code", country())

    private fun wanted() = JSONObject().put("include_assets", true).put("include_reviews", true)

    fun search(term: String): List<Item> {
        val input = JSONObject()
            .put("context", query())
            .put("search_term", term)
            .put("max_results", 40)
            .put("data_request", wanted())
        val reply = JSONObject(read("$API/IStoreQueryService/SearchSuggestions/v1/?input_json=${encode(input.toString())}"))
        return reply.getJSONObject("response").optJSONArray("store_items").objects().mapNotNull(::listed)
    }

    /** What the store says about each of [appIds], in their order; a delisted one is left out. */
    fun items(appIds: List<Int>): List<Item> {
        val found = HashMap<Int, Item>()
        for (batch in appIds.chunked(50)) {
            val input = JSONObject()
                .put("ids", JSONArray(batch.map { JSONObject().put("appid", it) }))
                .put("context", query())
                .put("data_request", wanted())
            val reply = JSONObject(read("$API/IStoreBrowseService/GetItems/v1/?input_json=${encode(input.toString())}"))
            reply.getJSONObject("response").optJSONArray("store_items").objects().mapNotNull(::listed)
                .forEach { found[it.appId] = it }
        }
        return appIds.mapNotNull(found::get)
    }

    private fun listed(game: JSONObject): Item? {
        val id = game.optInt("appid")
        val name = game.optString("name")
        if (id == 0 || name.isEmpty()) return null
        val assets = game.optJSONObject("assets")
        val header = assets?.optString("header").orEmpty()
        val format = assets?.optString("asset_url_format").orEmpty()
        val buy = game.optJSONObject("best_purchase_option")
        return Item(
            id,
            name,
            if (header.isEmpty() || format.isEmpty()) null else ART + format.replace("\${FILENAME}", header),
            price = buy?.optString("formatted_final_price")?.ifEmpty { null },
            original = buy?.optString("formatted_original_price")?.ifEmpty { null },
            discount = buy?.optInt("discount_pct") ?: 0,
            free = game.optBoolean("is_free"),
            review = game.optJSONObject("reviews")?.optJSONObject("summary_filtered")?.let {
                val label = it.optString("review_score_label")
                if (label.isEmpty()) null else "$label · ${it.optInt("percent_positive")} %"
            },
        )
    }

    fun product(appId: Int): Product {
        val reply = JSONObject(read("$STORE/api/appdetails?appids=$appId&l=$language&cc=${country()}"))
        val data = reply.optJSONObject(appId.toString())?.optJSONObject("data")
            ?: throw IOException("The store has no page for this game")
        val price = data.optJSONObject("price_overview")
        val discount = price?.optInt("discount_percent") ?: 0
        val brief = runCatching { items(listOf(appId)).firstOrNull() }.getOrNull()
        val item = Item(
            appId,
            data.optString("name"),
            data.optString("header_image").ifEmpty { brief?.image },
            price = price?.optString("final_formatted")?.ifEmpty { null },
            original = if (discount > 0) price?.optString("initial_formatted")?.ifEmpty { null } else null,
            discount = discount,
            free = data.optBoolean("is_free"),
            review = brief?.review,
        )
        fun words(key: String) = data.optJSONArray(key).let { list ->
            if (list == null) "" else (0 until list.length()).joinToString(", ") { list.optString(it) }
        }
        return Product(
            item,
            about = data.optString("short_description"),
            screenshots = data.optJSONArray("screenshots").objects()
                .map { it.optString("path_thumbnail") to it.optString("path_full") },
            developers = words("developers"),
            publishers = words("publishers"),
            released = data.optJSONObject("release_date")?.optString("date").orEmpty(),
            genres = data.optJSONArray("genres").objects().joinToString(", ") { it.optString("description") },
            requirements = data.optJSONObject("pc_requirements")?.let {
                it.optString("minimum") + it.optString("recommended")
            }.orEmpty(),
        )
    }

    /** The games the account wishes for, the most wished first. */
    fun wishlistIds(): List<Int> {
        val token = runCatching { "&access_token=" + encode(WebSession.get(context, session).accessToken) }.getOrDefault("")
        val reply = JSONObject(read("$API/IWishlistService/GetWishlist/v1/?steamid=${session.steamId}$token"))
        return reply.getJSONObject("response").optJSONArray("items").objects()
            .sortedBy { it.optInt("priority").takeIf { p -> p > 0 } ?: Int.MAX_VALUE }
            .map { it.optInt("appid") }
    }

    /** Puts a game on the wishlist or takes it off, as the button on the store's page does. */
    fun wish(appId: Int, on: Boolean) {
        SteamWeb.applyCookies(WebSession.get(context, session))
        val cookies = CookieManager.getInstance().getCookie(STORE).orEmpty()
        val id = cookies.split("; ").firstOrNull { it.startsWith("sessionid=") }?.substringAfter('=')
            ?: throw IOException("No session with the store")
        val address = "$STORE/api/${if (on) "addtowishlist" else "removefromwishlist"}"
        val reply = JSONObject(read(address, "sessionid=${encode(id)}&appid=$appId", cookies))
        if (!reply.optBoolean("success")) throw IOException("The store refused")
    }

    /** The address may carry a token, so it is in no error. */
    private fun read(address: String, form: String? = null, cookies: String? = null): String {
        val connection = URL(address).openConnection() as HttpURLConnection
        var done = false
        try {
            connection.connectTimeout = 15_000
            connection.readTimeout = 20_000
            connection.instanceFollowRedirects = false
            cookies?.let { connection.setRequestProperty("Cookie", it) }
            if (form != null) {
                connection.requestMethod = "POST"
                connection.doOutput = true
                connection.setRequestProperty("Content-Type", "application/x-www-form-urlencoded")
                connection.setRequestProperty("Origin", STORE)
                connection.outputStream.use { it.write(form.toByteArray()) }
            }
            if (connection.responseCode != 200) throw IOException("HTTP ${connection.responseCode}")
            val text = connection.inputStream.bufferedReader().use { it.readText() }
            done = true
            return text
        } finally {
            if (!done) connection.disconnect()
        }
    }

    private fun encode(text: String) = URLEncoder.encode(text, "UTF-8")

    private fun JSONArray?.objects(): List<JSONObject> =
        if (this == null) emptyList() else (0 until length()).mapNotNull { optJSONObject(it) }

    private companion object {
        const val API = "https://api.steampowered.com"
        const val STORE = "https://store.steampowered.com"
        const val ART = "https://shared.steamstatic.com/store_item_assets/"
    }
}
