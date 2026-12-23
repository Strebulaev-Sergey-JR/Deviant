package app.gamedeck

import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.os.Handler
import android.os.Looper
import android.util.LruCache
import android.widget.ImageView
import java.io.File
import java.net.HttpURLConnection
import java.net.URL
import java.util.concurrent.Executors

/** Game art: a small memory cache over files in the app cache. */
class Images(private val folder: File) {
    private val workers = Executors.newFixedThreadPool(6)
    private val main = Handler(Looper.getMainLooper())
    private val memory = object : LruCache<String, Art>((Runtime.getRuntime().maxMemory() / 8).toInt()) {
        override fun sizeOf(key: String, value: Art) = value.bytes
    }

    fun cover(view: ImageView, game: Game) {
        // For games without library art Steam makes "portrait.png": the header near the top of a
        // blurred page. The header itself, centred, looks better.
        val poster = game.poster?.takeUnless { it.substringBefore('?').endsWith("/portrait.png") }
        val url = poster ?: game.header ?: game.poster ?: classic(game.appId, "library_600x900.jpg")
        load(view, game.appId, url, if (url == game.header) 1 else 2)
    }

    fun header(view: ImageView, game: Game) =
        load(view, game.appId, game.header ?: classic(game.appId, "header.jpg"), 1)

    private fun classic(appId: Int, name: String) = "https://cdn.cloudflare.steamstatic.com/steam/apps/$appId/$name"

    fun trim() = memory.evictAll()

    fun close() {
        workers.shutdownNow()
        memory.evictAll()
    }

    private fun load(view: ImageView, appId: Int, url: String, sample: Int) {
        val key = "${appId}_${url.hashCode()}"
        if (view.tag == key && view.drawable != null) return
        view.tag = key
        val ready = memory.get(key)
        put(view, ready)
        if (ready != null || workers.isShutdown) return
        workers.execute {
            // The view may show another game by the time this runs.
            if (view.tag != key) return@execute
            val art = read(key, url, sample)?.let(::Art) ?: return@execute
            memory.put(key, art)
            main.post { if (view.tag == key) put(view, art) }
        }
    }

    private fun put(view: ImageView, art: Art?) = view.setImageDrawable(art?.let(::ArtDrawable))

    private fun read(key: String, url: String, sample: Int): Bitmap? = try {
        val file = File(folder, key)
        if (!file.exists()) {
            folder.mkdirs()
            val connection = URL(url).openConnection() as HttpURLConnection
            try {
                connection.connectTimeout = 10_000
                connection.readTimeout = 15_000
                if (connection.responseCode == 200) {
                    val part = File(folder, "$key.part")
                    connection.inputStream.use { input -> part.outputStream().use { input.copyTo(it) } }
                    part.renameTo(file)
                }
            } finally {
                connection.disconnect()
            }
        }
        BitmapFactory.decodeFile(
            file.path,
            BitmapFactory.Options().apply {
                inSampleSize = sample
                inPreferredConfig = Bitmap.Config.RGB_565
            },
        )
    } catch (e: Exception) {
        null
    }
}
