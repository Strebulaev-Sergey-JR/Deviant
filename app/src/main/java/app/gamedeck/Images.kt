package app.gamedeck

import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.os.Handler
import android.os.Looper
import android.util.LruCache
import android.view.View
import android.widget.ImageView
import java.io.File
import java.net.HttpURLConnection
import java.net.URL
import java.util.concurrent.LinkedBlockingDeque
import java.util.concurrent.ThreadPoolExecutor
import java.util.concurrent.TimeUnit

/** Game art: a small memory cache over files in the app cache. */
class Images(private val folder: File) {
    /** Newest first: after a fling, what is on screen loads before what has scrolled past. */
    private val queue = object : LinkedBlockingDeque<Runnable>() {
        override fun offer(element: Runnable) = offerFirst(element)
    }
    private val workers = ThreadPoolExecutor(6, 6, 0, TimeUnit.SECONDS, queue)
    private val main = Handler(Looper.getMainLooper())
    private val memory = object : LruCache<String, Art>((Runtime.getRuntime().maxMemory() / 5).toInt()) {
        override fun sizeOf(key: String, value: Art) = value.bytes
    }

    fun cover(view: ImageView, game: Game) {
        // For games without library art Steam makes "portrait.png": the header near the top of a
        // blurred page. The header itself, centred, looks better.
        val poster = game.poster?.takeUnless { it.substringBefore('?').endsWith("/portrait.png") }
        val url = poster ?: game.header ?: game.poster ?: classic(game.appId, "library_600x900_2x.jpg")
        // Three covers share a phone's width, and more of them a wider screen's.
        load(view, game.appId, url, view.resources.displayMetrics.run { minOf(widthPixels, heightPixels) / 3 })
    }

    fun header(view: ImageView, game: Game) = header(view, game.appId, headerAddress(game))

    fun header(view: ImageView, appId: Int, address: String) = load(view, appId, address, Int.MAX_VALUE)

    fun picture(view: ImageView, address: String, width: Int = Int.MAX_VALUE) = load(view, 0, address, width)

    /** A picture as it is, with nothing behind it: stickers and faces are partly clear. */
    fun plain(view: ImageView, address: String, width: Int) = load(view, 0, address, width, plain = true)

    fun trim() = memory.evictAll()

    fun close() {
        workers.shutdownNow()
        memory.evictAll()
    }

    /** [width] is how many pixels the picture is shown across: it is never made smaller than that. */
    private fun load(view: ImageView, appId: Int, url: String, width: Int, plain: Boolean = false) {
        val key = "${appId}_${url.hashCode()}"
        if (view.tag == key && view.drawable != null) return
        view.tag = key
        val ready = memory.get(key)
        put(view, ready, plain)
        if (ready != null || workers.isShutdown) return
        workers.execute {
            // The view may show another game by the time this runs.
            if (view.tag != key) return@execute
            val picture = read(key, url, width) ?: return@execute
            // A sticker is many frames, the first of which shows next to nothing.
            val moving = if (plain) Apng.read(File(folder, key), view.resources) else null
            if (moving != null) {
                main.post {
                    if (view.tag == key) {
                        view.setImageDrawable(moving)
                        moving.start()
                    }
                }
                return@execute
            }
            val art = Art(picture)
            memory.put(key, art)
            main.post { if (view.tag == key) put(view, art, plain) }
        }
    }

    private fun put(view: ImageView, art: Art?, plain: Boolean) {
        if (plain) view.setImageBitmap(art?.picture) else view.setImageDrawable(art?.let(::ArtDrawable))
        // The name under a tile's picture is not drawn once the picture covers it.
        (view.parent as? PosterLayout)?.findViewById<View>(R.id.name)?.visibility =
            if (art == null) View.VISIBLE else View.INVISIBLE
    }

    private fun read(key: String, url: String, width: Int): Bitmap? = try {
        val file = File(folder, key)
        if (!file.exists()) {
            folder.mkdirs()
            download(url, key, file)
        }
        val size = BitmapFactory.Options().apply { inJustDecodeBounds = true }
        BitmapFactory.decodeFile(file.path, size)
        var sample = 1
        while (size.outWidth / (sample * 2) >= width) sample *= 2
        // All the colours the file has: with fewer, skies and shadows show bands.
        BitmapFactory.decodeFile(file.path, BitmapFactory.Options().apply { inSampleSize = sample }).also { if (it == null) file.delete() }
    } catch (e: Exception) {
        null
    }

    /** A finished connection is left open for the next picture; only a failed one is torn down. */
    private fun download(url: String, key: String, file: File) {
        val connection = URL(url).openConnection() as HttpURLConnection
        var done = false
        try {
            connection.connectTimeout = 10_000
            connection.readTimeout = 15_000
            if (connection.responseCode != 200) return
            // Two views can ask for one picture at once, so each thread writes its own part.
            val part = File(folder, "$key.${Thread.currentThread().id}.part")
            connection.inputStream.use { input -> part.outputStream().use { input.copyTo(it) } }
            part.renameTo(file)
            done = true
        } finally {
            if (!done) connection.disconnect()
        }
    }

    companion object {
        private fun classic(appId: Int, name: String) = "https://cdn.cloudflare.steamstatic.com/steam/apps/$appId/$name"

        fun headerAddress(game: Game) = game.header ?: classic(game.appId, "header.jpg")

        fun splashAddress(game: Game) = game.splash ?: headerAddress(game)
    }
}
