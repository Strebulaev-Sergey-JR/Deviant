package app.gamedeck.stores

import android.content.Context
import app.gamedeck.ContentFile
import app.gamedeck.Depot
import app.gamedeck.Piece
import app.gamedeck.Wanted
import java.io.Closeable
import java.io.File
import java.util.concurrent.atomic.AtomicLong

/** What brings pieces from a store's servers. Each [Wanted] is told of its data on whatever thread has it. */
interface Bringer : Closeable {
    /** How many bytes have come over the net. */
    val fetched: AtomicLong

    /** Waits while enough is on its way already. */
    fun want(wanted: Wanted)

    /** Waits until everything has arrived. */
    fun finish()
}

/** What [app.gamedeck.Installer] needs of a store to put a game's files together. */
interface ContentSource {
    fun bringer(): Bringer

    /** Whether the first [Piece.size] bytes of [data] are what [piece] holds. Where that cannot be told, no. */
    fun holds(piece: Piece, data: ByteArray): Boolean

    /** Whether [holds] can ever say yes. */
    val tellsPieces: Boolean get() = true

    /** Whether the whole of [file] lies at [at] already, where the store can tell that of a whole file only. */
    fun whole(file: ContentFile, at: File): Boolean = false
}

/** The content of a game of a store other than Steam. */
interface StoreContent : ContentSource {
    /** The files of the game's Windows version. */
    val files: List<ContentFile>

    /** Writes down what a start of the game will need. */
    fun note(context: Context, appId: Int)

    companion object {
        /** Such games have no depots of Steam's kind, and need no key. */
        val NO_DEPOT = Depot(0, 0, ByteArray(0))

        /** Asks the store what the game with this number is made of. Not for the main thread. */
        fun of(context: Context, appId: Int): StoreContent {
            val id = StoreIds.id(context, appId) ?: throw app.gamedeck.NotAvailableException()
            return when (StoreIds.store(appId)) {
                Store.GOG -> app.gamedeck.stores.gog.GogContent.load(context, id)
                Store.EPIC -> app.gamedeck.stores.epic.EpicContent.load(context, id)
                Store.STEAM -> error("Steam's content comes from GameContent")
            }
        }
    }
}

/** A part of one of a store's chunks: [size] bytes from [skip] on of what [chunk] unpacks to. */
class ChunkPiece(id: ByteArray, offset: Long, packed: Int, size: Int, val chunk: Chunk, val skip: Int) : Piece(id, offset, packed, size, 0)

/**
 * A chunk as a store's servers give it: [packed] bytes there, [size] once unpacked. [address] is asked
 * for again after [refused], as some addresses count only for a while. [unpack] also checks the data.
 */
class Chunk(
    val name: String,
    val packed: Int,
    val size: Int,
    val address: () -> String,
    val unpack: (ByteArray) -> ByteArray,
    val refused: (String) -> Unit = {},
)

/** Several connections that fetch and unpack chunks. A chunk that several files share is fetched once. */
class ChunkFetcher : Bringer {
    override val fetched = AtomicLong()

    private val lock = Object()
    private val queue = ArrayDeque<Chunk>()
    private val waiting = HashMap<String, MutableList<Wanted>>()

    /** The last unpacked ones, for the files that come next. */
    private val kept = LinkedHashMap<String, ByteArray>(16, 0.75f, true)
    private var held = 0L
    private var left = 0
    @Volatile private var over = false
    private var failure: Exception? = null

    private val threads = List(CONNECTIONS) {
        kotlin.concurrent.thread(name = "chunk-$it", isDaemon = true) {
            // Behind whatever the player is looking at.
            android.os.Process.setThreadPriority(
                android.os.Process.THREAD_PRIORITY_DEFAULT + android.os.Process.THREAD_PRIORITY_LESS_FAVORABLE,
            )
            try {
                work()
            } catch (e: Exception) {
                fail(e)
            }
        }
    }

    override fun want(wanted: Wanted) {
        val chunk = (wanted.piece as ChunkPiece).chunk
        var data: ByteArray? = null
        synchronized(lock) {
            check()
            left++
            data = kept[chunk.name]
            if (data == null) {
                val others = waiting[chunk.name]
                if (others != null) {
                    others += wanted
                } else {
                    while (queue.size >= AHEAD && !over) lock.wait(200)
                    check()
                    waiting[chunk.name] = mutableListOf(wanted)
                    queue.addLast(chunk)
                    lock.notifyAll()
                }
            }
        }
        data?.let { give(wanted, it) }
    }

    override fun finish() = synchronized(lock) {
        while (left > 0) {
            check()
            lock.wait(200)
        }
        check()
    }

    private fun check() {
        failure?.let { throw it }
    }

    private fun fail(e: Exception) = synchronized(lock) {
        if (!over) failure = e
        over = true
        lock.notifyAll()
    }

    private fun give(wanted: Wanted, data: ByteArray) {
        val piece = wanted.piece as ChunkPiece
        if (piece.skip < 0 || piece.skip + piece.size > data.size) throw java.io.IOException("A chunk is too short")
        wanted.arrived(if (piece.skip == 0) data else data.copyOfRange(piece.skip, piece.skip + piece.size))
        synchronized(lock) {
            left--
            lock.notifyAll()
        }
    }

    private fun work() {
        while (!over) {
            val chunk = synchronized(lock) {
                if (queue.isEmpty()) lock.wait(200)
                queue.removeFirstOrNull()?.also { lock.notifyAll() }
            } ?: continue
            val data = bring(chunk) ?: return
            val wanted = synchronized(lock) {
                kept[chunk.name] = data
                held += data.size
                val oldest = kept.entries.iterator()
                while (held > KEPT && oldest.hasNext()) {
                    held -= oldest.next().value.size
                    oldest.remove()
                }
                waiting.remove(chunk.name).orEmpty()
            }
            if (over) return
            wanted.forEach { give(it, data) }
        }
    }

    private fun bring(chunk: Chunk): ByteArray? {
        var tries = 0
        while (!over) {
            try {
                val address = chunk.address()
                val answer = StoreHttp.ask(address)
                if (answer.code == 403 || answer.code == 401) chunk.refused(address)
                if (answer.code != 200) throw java.io.IOException("HTTP ${answer.code}")
                fetched.addAndGet(answer.body.size.toLong())
                return chunk.unpack(answer.body)
            } catch (e: java.io.IOException) {
                if (++tries >= TRIES) throw e
                Thread.sleep(minOf(tries * 400L, 4000L))
            }
        }
        return null
    }

    /** Ends everything, whether it is done or not. No piece arrives after this. */
    override fun close() {
        synchronized(lock) {
            over = true
            lock.notifyAll()
        }
        for (thread in threads) thread.join(JOIN)
    }

    private companion object {
        const val CONNECTIONS = 4
        const val AHEAD = 12
        const val KEPT = 32L shl 20
        const val TRIES = 8
        const val JOIN = 5000L
    }
}
