package app.gamedeck.stores

import app.gamedeck.ContentFile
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
