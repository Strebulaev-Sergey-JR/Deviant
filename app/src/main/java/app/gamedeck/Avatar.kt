package app.gamedeck

import android.content.Context
import android.graphics.Bitmap
import android.graphics.ImageDecoder
import android.net.Uri
import app.gamedeck.stores.Store
import app.gamedeck.stores.StoreAccounts
import app.gamedeck.stores.StoreHttp
import org.json.JSONObject
import java.io.File
import java.io.IOException
import kotlin.math.max

/**
 * The picture on the player's own card: Steam's, GOG's, or one of the phone's. Epic gives an account
 * no picture that could be shown.
 */
object Avatar {
    enum class Source(val key: String) { STEAM("steam"), GOG("gog"), OWN("own") }

    private const val SIZE = 256

    private fun prefs(context: Context) = context.getSharedPreferences("avatar", Context.MODE_PRIVATE)

    fun file(context: Context) = File(context.filesDir, "avatar.png")

    /** The sources there are a picture from now. */
    fun offered(context: Context, session: Session?) = listOfNotNull(
        Source.STEAM.takeIf { session != null },
        Source.GOG.takeIf { StoreAccounts.connected(context, Store.GOG) },
        Source.OWN,
    )

    /** What the player chose, while it can be had; else the first account's. */
    fun source(context: Context, session: Session?): Source? {
        val there = offered(context, session).filter { it != Source.OWN || file(context).isFile }
        return there.firstOrNull { it.key == prefs(context).getString("source", null) } ?: there.firstOrNull()
    }

    fun choose(context: Context, source: Source) = prefs(context).edit().putString("source", source.key).apply()

    fun gog(context: Context): String? = prefs(context).getString("gog", null)

    /** Asks GOG for the account's picture and keeps its address. Not for the main thread. */
    fun fetchGog(context: Context) {
        val user = StoreAccounts.load(context, Store.GOG)?.userId ?: return
        val answer = StoreHttp.ask("https://users.gog.com/users/$user")
        if (answer.code != 200) return
        val pictures = JSONObject(answer.text).optJSONObject("avatar") ?: return
        val address = listOf("large_2x", "large", "medium_2x", "medium", "small_2x", "small")
            .firstNotNullOfOrNull { pictures.optString(it).takeIf(String::isNotEmpty) } ?: return
        val whole = if (address.startsWith("//")) "https:$address" else address
        if (whole.startsWith("https://")) prefs(context).edit().putString("gog", whole).apply()
    }

    /** Keeps the middle square of a picture of the phone. Not for the main thread. */
    fun keep(context: Context, picture: Uri) {
        val whole = ImageDecoder.decodeBitmap(ImageDecoder.createSource(context.contentResolver, picture)) { decoder, info, _ ->
            val scale = SIZE.toFloat() / minOf(info.size.width, info.size.height)
            if (scale < 1) {
                decoder.setTargetSize(max(1, (info.size.width * scale).toInt()), max(1, (info.size.height * scale).toInt()))
            }
            decoder.allocator = ImageDecoder.ALLOCATOR_SOFTWARE
        }
        val side = minOf(whole.width, whole.height)
        val square = Bitmap.createBitmap(whole, (whole.width - side) / 2, (whole.height - side) / 2, side, side)
        val next = File(file(context).path + ".new")
        next.outputStream().use { if (!square.compress(Bitmap.CompressFormat.PNG, 100, it)) throw IOException("Not written") }
        if (!next.renameTo(file(context))) throw IOException("Not kept")
    }

    /** Forgets what was GOG's when it is signed out. */
    fun forgetGog(context: Context) = prefs(context).edit().remove("gog").apply()
}
