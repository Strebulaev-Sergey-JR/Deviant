package app.gamedeck

import java.io.File
import java.io.IOException
import java.io.InputStream
import java.io.RandomAccessFile
import java.net.HttpURLConnection
import java.net.URL
import java.util.concurrent.locks.ReentrantLock
import kotlin.concurrent.thread
import kotlin.concurrent.withLock

/**
 * A file of [size] bytes that is read here while it still downloads into [file]. What an earlier
 * try brought is read first, and the rest asked for from there on. A connection that breaks is
 * made again a few times before the reader hears of it.
 */
class Arrival(private val from: URL, private val file: File, private val size: Long) : InputStream() {
    private val lock = ReentrantLock()
    private val more = lock.newCondition()

    /** How much can be read. */
    private var here = file.length().takeIf { it <= size } ?: 0L
    private var read = 0L
    @Volatile private var closed = false

    /** Why no more comes. */
    var failure: IOException? = null
        private set

    private val reader = RandomAccessFile(file, "rw")

    init {
        if (here < size) thread(name = "arrival", isDaemon = true) {
            try {
                fetch()
            } catch (e: IOException) {
                lock.withLock {
                    failure = e
                    more.signalAll()
                }
            }
        }
    }

    private fun fetch() {
        var tries = 0
        while (true) {
            val before = here
            try {
                fetch(before)
                return
            } catch (e: IOException) {
                if (closed) return
                // As long as something comes each time it is worth going on.
                tries = if (here > before) 1 else tries + 1
                if (tries >= TRIES) throw e
                Thread.sleep(tries * 1000L)
            }
        }
    }

    private fun fetch(start: Long) {
        val connection = from.openConnection() as HttpURLConnection
        try {
            connection.connectTimeout = 15_000
            connection.readTimeout = 30_000
            if (start > 0) connection.setRequestProperty("Range", "bytes=$start-")
            val answer = connection.responseCode
            if (answer != 200 && answer != 206) throw IOException("HTTP $answer")
            RandomAccessFile(file, "rw").use { writer ->
                // A server that knows nothing of ranges sends the same bytes over again.
                var at = if (answer == 206) start else 0L
                writer.seek(at)
                val buffer = ByteArray(1 shl 17)
                val input = connection.inputStream
                while (at < size) {
                    val count = input.read(buffer, 0, minOf(buffer.size.toLong(), size - at).toInt())
                    if (count < 0) throw IOException("The connection ended early")
                    writer.write(buffer, 0, count)
                    at += count
                    lock.withLock {
                        if (closed) return
                        here = maxOf(here, at)
                        more.signalAll()
                    }
                }
            }
        } finally {
            connection.disconnect()
        }
    }

    override fun read(): Int {
        val one = ByteArray(1)
        return if (read(one, 0, 1) < 0) -1 else one[0].toInt() and 0xff
    }

    override fun read(into: ByteArray, offset: Int, length: Int): Int {
        if (read >= size) return -1
        val ready = lock.withLock {
            while (here <= read) {
                failure?.let { throw it }
                more.await()
            }
            here - read
        }
        val count = reader.read(into, offset, minOf(ready, length.toLong()).toInt())
        if (count > 0) read += count
        return count
    }

    override fun close() {
        lock.withLock { closed = true }
        reader.close()
    }

    private companion object {
        const val TRIES = 5
    }
}
