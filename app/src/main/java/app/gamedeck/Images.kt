package app.gamedeck

import android.graphics.Bitmap
import android.graphics.ImageDecoder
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
import kotlin.math.abs
import kotlin.math.max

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
        // Steam has a picture under a game's number; another store's numbers mean nothing to it.
        val url = poster ?: game.header ?: game.poster
            ?: if (game.appId < 0) "" else classic(game.appId, "library_600x900_2x.jpg")
        // Three covers share a phone's width. On wider screens there are more of them, and none is larger than this.
        val width = view.resources.displayMetrics.run { minOf(minOf(widthPixels, heightPixels) / 3, view.px(WIDEST_COVER)) }
        load(view, game.appId, url, width, shape = 1.5f)
    }

    fun header(view: ImageView, game: Game) = header(view, game.appId, headerAddress(game))

    /** The game's cover for a small round frame, which shows its middle. */
    fun round(view: ImageView, game: Game) = plain(
        view, game.poster?.takeUnless { it.substringBefore('?').endsWith("/portrait.png") } ?: headerAddress(game), view.px(80),
    )

    fun header(view: ImageView, appId: Int, address: String) = load(view, appId, address, Int.MAX_VALUE)

    fun picture(view: ImageView, address: String, width: Int = Int.MAX_VALUE) = load(view, 0, address, width)

    /** A picture as it is, with nothing behind it: stickers and faces are partly clear. */
    fun plain(view: ImageView, address: String, width: Int) = load(view, 0, address, width, plain = true)

    fun trim() = memory.evictAll()

    /** Keeps the files within [ROOM]: those not looked at for the longest go first, to be fetched again if wanted. */
    fun prune() = workers.execute {
        var room = ROOM
        folder.listFiles().orEmpty().map { it to it.lastModified() }.sortedByDescending { it.second }.forEach { (file, _) ->
            room -= file.length()
            if (room < 0) file.delete()
        }
    }

    fun close() {
        workers.shutdownNow()
        memory.evictAll()
    }

    /**
     * [width] is how many pixels the picture is shown across, and as many of them it gets. [shape] is
     * the height of its frame for a width of one, where that is known.
     */
    private fun load(view: ImageView, appId: Int, url: String, width: Int, plain: Boolean = false, shape: Float? = null) {
        val name = "${appId}_${url.hashCode()}"
        val key = "$name@$width"
        if (view.tag == key && view.drawable != null) return
        view.tag = key
        val ready = memory.get(key)
        put(view, ready, plain)
        if (ready != null || workers.isShutdown) return
        workers.execute {
            // The view may show another game by the time this runs.
            if (view.tag != key) return@execute
            val art = read(name, url, width, plain, shape) ?: return@execute
            // A sticker is many frames, the first of which shows next to nothing.
            val moving = if (plain) Apng.read(File(folder, name), view.resources) else null
            if (moving != null) {
                main.post {
                    if (view.tag == key) {
                        view.setImageDrawable(moving)
                        moving.start()
                    }
                }
                return@execute
            }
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

    private fun read(name: String, url: String, width: Int, plain: Boolean, shape: Float?): Art? {
        // A cover the player has picked is a file of the app's already.
        val file = if (url.startsWith("/")) File(url) else File(folder, name)
        return try {
            if (!file.exists()) {
                folder.mkdirs()
                download(url, name, file)
            } else {
                // When it was last looked at, which [prune] goes by.
                file.setLastModified(System.currentTimeMillis())
            }
            val picture = decode(file, width)
            // Nothing of what lies behind is seen where the picture fills its frame.
            val fills = plain || shape != null && abs(picture.width * shape - picture.height) <= 1
            Art(picture, if (fills) null else decode(file, Art.BLUR_WIDTH, forReading = true))
        } catch (e: ImageDecoder.DecodeException) {
            // It did not arrive whole, so the next time it is asked for again.
            file.delete()
            null
        } catch (e: Exception) {
            null
        }
    }

    /** In the size it is shown in: most of the work of reading a large picture is saved by that, and most of its memory. */
    private fun decode(file: File, width: Int, forReading: Boolean = false): Bitmap =
        ImageDecoder.decodeBitmap(ImageDecoder.createSource(file)) { decoder, info, _ ->
            val (wide, high) = info.size.width to info.size.height
            if (wide > width) decoder.setTargetSize(width, max(1, (high.toLong() * width / wide).toInt()))
            // Otherwise Android may put it where only the graphics chip can read it, which spares sending it there.
            if (forReading) decoder.allocator = ImageDecoder.ALLOCATOR_SOFTWARE
        }

    /** A finished connection is left open for the next picture; only a failed one is torn down. */
    private fun download(url: String, name: String, file: File) {
        val connection = URL(url).openConnection() as HttpURLConnection
        var done = false
        try {
            connection.connectTimeout = 10_000
            connection.readTimeout = 15_000
            if (connection.responseCode != 200) return
            // Two views can ask for one picture at once, so each thread writes its own part.
            val part = File(folder, "$name.${Thread.currentThread().id}.part")
            connection.inputStream.use { input -> part.outputStream().use { input.copyTo(it) } }
            part.renameTo(file)
            done = true
        } finally {
            if (!done) connection.disconnect()
        }
    }

    companion object {
        /** In the phone's own measure: with more room than this there is a fourth cover, or a fifth. */
        private const val WIDEST_COVER = 148

        /** Far more than the covers of a large library take. */
        private const val ROOM = 256L shl 20

        private fun classic(appId: Int, name: String) = "https://cdn.cloudflare.steamstatic.com/steam/apps/$appId/$name"

        fun headerAddress(game: Game) =
            game.header ?: if (game.appId < 0) game.poster.orEmpty() else classic(game.appId, "header.jpg")

        fun splashAddress(game: Game) = game.splash ?: headerAddress(game)
    }
}
