package app.gamedeck

import android.os.Process
import app.gamedeck.stores.Bringer
import java.io.IOException
import java.net.HttpURLConnection
import java.net.URL
import java.util.concurrent.ArrayBlockingQueue
import java.util.concurrent.ConcurrentHashMap
import java.util.concurrent.ConcurrentLinkedQueue
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicInteger
import java.util.concurrent.atomic.AtomicLong
import kotlin.concurrent.thread

/** A piece to be fetched for [depot]. [arrived] gets it unpacked and is right to write it down at once. */
class Wanted(val piece: Piece, val depot: Depot, val arrived: (ByteArray) -> Unit) {
    var tries = 0
}

/** One of Steam's content servers. */
class Source(val host: String, val name: String) {
    val active = AtomicInteger()
    val failures = AtomicInteger()

    /** What some of them want to see before they hand out a depot. */
    val passes = ConcurrentHashMap<Int, String>()
}

/**
 * Brings pieces of a game from Steam's servers: several connections at once, each to the best server
 * that is not too busy, and a few threads that unpack what they bring. Both work in memory that is
 * used over and over, and whoever is faster waits for the other.
 */
class Fetcher(private val sources: List<Source>, private val pass: (Source, Depot) -> String?) : Bringer {
    private class Packed(val wanted: Wanted, val bytes: ByteArray)

    private val workers = (Runtime.getRuntime().availableProcessors() / 2).coerceIn(2, 4)
    private val waiting = ArrayBlockingQueue<Wanted>(CONNECTIONS * 4)
    private val again = ConcurrentLinkedQueue<Wanted>()
    private val packed = ArrayBlockingQueue<Packed>(CONNECTIONS + workers)
    private val buffers = ArrayBlockingQueue<ByteArray>(CONNECTIONS + workers)
    private val connections = ConcurrentHashMap.newKeySet<HttpURLConnection>()
    private val left = AtomicInteger()

    @Volatile private var over = false
    @Volatile private var failure: Exception? = null

    /** How many bytes have come over the net. */
    override val fetched = AtomicLong()

    private val threads = List(CONNECTIONS) { thread(name = "fetch-$it", isDaemon = true) { guarded(::fetch) } } +
        List(workers) {
            thread(name = "unpack-$it", isDaemon = true) {
                // Behind whatever the player is looking at.
                Process.setThreadPriority(Process.THREAD_PRIORITY_DEFAULT + Process.THREAD_PRIORITY_LESS_FAVORABLE)
                guarded(::unpack)
            }
        }

    init {
        repeat(CONNECTIONS + workers) { buffers.add(ByteArray(Unpacker.USUAL)) }
    }

    /** Waits while enough is on its way already. */
    override fun want(wanted: Wanted) {
        left.incrementAndGet()
        do check() while (!waiting.offer(wanted, 200, TimeUnit.MILLISECONDS))
    }

    /** Waits until everything has arrived. */
    override fun finish() {
        while (left.get() > 0) {
            check()
            Thread.sleep(20)
        }
        check()
    }

    private fun check() {
        failure?.let { throw it }
    }

    private fun guarded(work: () -> Unit) = try {
        work()
    } catch (e: Exception) {
        fail(e)
    }

    private fun fail(e: Exception) {
        if (over) return
        failure = e
        over = true
    }

    private fun fetch() {
        while (!over) {
            val wanted = again.poll() ?: waiting.poll(200, TimeUnit.MILLISECONDS) ?: continue
            var buffer: ByteArray? = null
            while (buffer == null && !over) buffer = buffers.poll(200, TimeUnit.MILLISECONDS)
            var bytes = buffer ?: return
            if (bytes.size < wanted.piece.packed) bytes = ByteArray(wanted.piece.packed)
            val source = sources.withIndex().minByOrNull { (place, it) -> place + it.active.get() * BUSY + it.failures.get() * FAILED }!!.value
            source.active.incrementAndGet()
            try {
                receive(source, wanted, bytes)
                source.failures.updateAndGet { it / 2 }
                fetched.addAndGet(wanted.piece.packed.toLong())
                // There is room: there are no more buffers than that.
                packed.add(Packed(wanted, bytes))
            } catch (e: IOException) {
                buffers.add(bytes)
                source.failures.incrementAndGet()
                retry(wanted, e)
            } finally {
                source.active.decrementAndGet()
            }
        }
    }

    private fun retry(wanted: Wanted, e: IOException) {
        if (over) return
        if (++wanted.tries >= TRIES) return fail(e)
        Thread.sleep(minOf(wanted.tries * 400L, 4000L))
        again.add(wanted)
    }

    private fun receive(source: Source, wanted: Wanted, into: ByteArray) {
        val token = source.passes[wanted.depot.id].orEmpty()
        val id = wanted.piece.id.joinToString("") { "%02x".format(it) }
        val connection = URL("https://${source.host}/depot/${wanted.depot.id}/chunk/$id$token").openConnection() as HttpURLConnection
        connections += connection
        var whole = false
        try {
            connection.connectTimeout = 10_000
            connection.readTimeout = 20_000
            val answer = connection.responseCode
            if (answer == 403) {
                // One pass for all connections that were turned away together.
                synchronized(source) {
                    if (source.passes[wanted.depot.id].orEmpty() == token) pass(source, wanted.depot)?.let { source.passes[wanted.depot.id] = it }
                }
            }
            if (answer != 200) throw IOException("HTTP $answer")
            val input = connection.inputStream
            var done = 0
            while (done < wanted.piece.packed) {
                val count = input.read(into, done, wanted.piece.packed - done)
                if (count < 0) throw IOException("The connection ended early")
                done += count
            }
            // Read to its very end, the connection can be used for the next one.
            whole = input.read() < 0
            input.close()
        } finally {
            if (!whole) connection.disconnect()
            connections -= connection
        }
    }

    private fun unpack() = Unpacker().use { unpacker ->
        while (!over) {
            val next = packed.poll(200, TimeUnit.MILLISECONDS) ?: continue
            val wanted = next.wanted
            val right = try {
                unpacker.unpack(next.bytes, wanted.piece.packed, wanted.piece, wanted.depot.key)
                true
            } catch (e: IOException) {
                retry(wanted, e)
                false
            }
            buffers.add(next.bytes)
            if (!right) continue
            wanted.arrived(unpacker.data)
            left.decrementAndGet()
        }
    }

    /** Ends everything, whether it is done or not. No piece arrives after this. */
    override fun close() {
        over = true
        connections.forEach { it.disconnect() }
        for (thread in threads) thread.join(JOIN)
    }

    private companion object {
        const val CONNECTIONS = 10

        /** A busy server makes way for the second one after it, and one that has just failed for many. */
        const val BUSY = 2
        const val FAILED = 8
        const val TRIES = 10
        const val JOIN = 5000L
    }
}
