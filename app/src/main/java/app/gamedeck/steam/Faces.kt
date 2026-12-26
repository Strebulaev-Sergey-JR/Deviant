package app.gamedeck.steam

import android.content.Context
import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.graphics.ImageDecoder
import android.net.Uri
import android.os.Handler
import android.os.Looper
import android.util.LruCache
import java.net.HttpURLConnection
import java.net.URL
import java.util.concurrent.LinkedBlockingQueue
import java.util.concurrent.ThreadPoolExecutor
import java.util.concurrent.TimeUnit
import kotlin.math.max

/**
 * The small pictures that stand among the words of a conversation: faces, and the player's own
 * photos on their way. Unlike a picture in a view of its own, they are asked for while the words are
 * put together: what is not there yet is fetched, and the asker told when it is. Main thread only.
 */
object Faces {
    private const val KEPT = 4 * 1024 * 1024

    private val main = Handler(Looper.getMainLooper())
    private val workers = ThreadPoolExecutor(2, 2, 30, TimeUnit.SECONDS, LinkedBlockingQueue<Runnable>()).apply {
        allowCoreThreadTimeOut(true)
    }
    private val cache = object : LruCache<String, Bitmap>(KEPT) {
        override fun sizeOf(key: String, value: Bitmap) = value.byteCount
    }
    private val waiting = HashMap<String, MutableSet<() -> Unit>>()

    /** What could not be had is not asked for again and again. */
    private val failed = HashSet<String>()

    fun face(name: String, ready: () -> Unit): Bitmap? = get(Rich.face(name), ready) {
        val connection = URL(Rich.face(name)).openConnection() as HttpURLConnection
        connection.connectTimeout = 10_000
        connection.readTimeout = 15_000
        check(connection.responseCode == 200)
        connection.inputStream.use { BitmapFactory.decodeStream(it) }!!
    }

    /** A photo of the phone's, no larger than [side] pixels. */
    fun photo(context: Context, picture: Uri, side: Int, ready: () -> Unit): Bitmap? {
        val app = context.applicationContext
        return get(picture.toString(), ready) {
            ImageDecoder.decodeBitmap(ImageDecoder.createSource(app.contentResolver, picture)) { decoder, info, _ ->
                val longest = max(info.size.width, info.size.height)
                if (longest > side) {
                    decoder.setTargetSize(max(1, info.size.width * side / longest), max(1, info.size.height * side / longest))
                }
            }
        }
    }

    private fun get(key: String, ready: () -> Unit, read: () -> Bitmap): Bitmap? {
        cache.get(key)?.let { return it }
        if (key in failed) return null
        waiting[key]?.let {
            it += ready
            return null
        }
        waiting[key] = mutableSetOf(ready)
        workers.execute {
            val picture = runCatching(read).getOrNull()
            main.post {
                if (picture == null) failed += key else cache.put(key, picture)
                waiting.remove(key)?.forEach { it() }
            }
        }
        return null
    }
}
