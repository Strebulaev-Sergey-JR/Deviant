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
    private val workers = Executors.newFixedThreadPool(3)
    private val main = Handler(Looper.getMainLooper())
    private val memory = object : LruCache<String, Bitmap>(24 * 1024 * 1024) {
        override fun sizeOf(key: String, value: Bitmap) = value.byteCount
    }

    fun cover(view: ImageView, appId: Int) = load(view, appId, "library_600x900.jpg", 2)

    fun header(view: ImageView, appId: Int) = load(view, appId, "header.jpg", 1)

    fun trim() = memory.evictAll()

    fun close() {
        workers.shutdownNow()
        memory.evictAll()
    }

    private fun load(view: ImageView, appId: Int, name: String, sample: Int) {
        val key = "${appId}_$name"
        view.tag = key
        val ready = memory.get(key)
        view.setImageBitmap(ready)
        if (ready != null || workers.isShutdown) return
        workers.execute {
            // The view may show another game by the time this runs.
            if (view.tag != key) return@execute
            val bitmap = read(key, "https://cdn.cloudflare.steamstatic.com/steam/apps/$appId/$name", sample)
                ?: return@execute
            memory.put(key, bitmap)
            main.post { if (view.tag == key) view.setImageBitmap(bitmap) }
        }
    }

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
        BitmapFactory.decodeFile(file.path, BitmapFactory.Options().apply { inSampleSize = sample })
    } catch (e: Exception) {
        null
    }
}
