package app.gamedeck

import java.io.File
import java.io.FilterInputStream
import java.io.IOException
import java.io.InputStream
import java.net.HttpURLConnection
import java.net.URL

/** The files of the newest build of a channel, all under [base]. What of [Updater] needs no phone. */
class Releases(private val base: String) {
    /** The number of the newest build. */
    fun latest(): Long = download("version.txt") { it.bufferedReader().readText().trim().toLong() }

    /**
     * Where in [folder] the APK of the build [latest] goes, or null where the [installed] one is no older.
     * What was downloaded of other builds is removed.
     */
    fun place(folder: File, latest: Long, installed: Long): File? {
        val apk = File(folder, "update-$latest.apk")
        folder.listFiles { file -> file.name.startsWith("update-") && file != apk }?.forEach { it.delete() }
        if (latest > installed) return apk
        apk.delete()
        return null
    }

    /**
     * Downloads [name], [packed] bytes large, and writes what [unpack] makes of it to [apk], which is
     * there only once it is whole. Tells [progress] each percent, and null at the end.
     */
    fun fetch(name: String, apk: File, packed: Long, unpack: (InputStream) -> InputStream, progress: (Int?) -> Unit) {
        val part = File(apk.path.removeSuffix(".apk") + ".part")
        progress(0)
        try {
            download(name) { input ->
                val counted = Counted(input, packed) { progress(it) }
                part.outputStream().use { unpack(counted.buffered(1 shl 16)).copyTo(it, 1 shl 16) }
            }
        } finally {
            progress(null)
        }
        if (!part.renameTo(apk)) throw IOException("No room for the update")
    }

    /** How large a file of the release is, without fetching it. */
    fun length(name: String): Long {
        val connection = URL(base + name).openConnection() as HttpURLConnection
        connection.connectTimeout = 15_000
        connection.readTimeout = 30_000
        connection.useCaches = false
        connection.requestMethod = "HEAD"
        // Or the answer could be of a packed copy, whose length is not the file's.
        connection.setRequestProperty("Accept-Encoding", "identity")
        try {
            if (connection.responseCode != 200) throw IOException("HTTP ${connection.responseCode}")
            return connection.contentLengthLong
        } finally {
            connection.disconnect()
        }
    }

    fun <T> download(name: String, read: (InputStream) -> T): T {
        val connection = URL(base + name).openConnection() as HttpURLConnection
        connection.connectTimeout = 15_000
        connection.readTimeout = 30_000
        connection.useCaches = false
        var done = false
        try {
            if (connection.responseCode != 200) throw IOException("HTTP ${connection.responseCode}")
            return connection.inputStream.use(read).also { done = true }
        } finally {
            if (!done) connection.disconnect()
        }
    }

    /** Tells [told] how many percent of [all] bytes have been read, each percent once. */
    private class Counted(input: InputStream, private val all: Long, private val told: (Int) -> Unit) : FilterInputStream(input) {
        private var read = 0L
        private var last = 0

        override fun read(): Int = super.read().also { if (it >= 0) count(1) }

        override fun read(buffer: ByteArray, offset: Int, length: Int): Int =
            super.read(buffer, offset, length).also { if (it > 0) count(it) }

        private fun count(bytes: Int) {
            read += bytes
            // A release that does not say how large it is shows no progress rather than a false one.
            if (all <= 0) return
            val percent = (read * 100 / all).toInt().coerceAtMost(100)
            if (percent == last) return
            last = percent
            told(percent)
        }
    }
}
