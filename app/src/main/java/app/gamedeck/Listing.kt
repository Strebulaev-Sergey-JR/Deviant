package app.gamedeck

import java.io.Closeable
import java.io.DataInputStream
import java.io.DataOutputStream
import java.io.EOFException
import java.io.File
import java.io.FileOutputStream
import java.io.IOException
import java.util.BitSet

/** A piece of a file, as Steam cuts it up. [id] names it on the servers, where it takes [packed] bytes. */
open class Piece(val id: ByteArray, val offset: Long, val packed: Int, val size: Int, val checksum: Int) {
    fun same(other: Piece) = size == other.size && id.contentEquals(other.id)
}

/** A file of a game as it was written down. [changed] is when it was finished, or 0 while it is not. */
class Listed(val path: String, val size: Long, val changed: Long, val pieces: List<Piece>)

/** The files of a game, kept beside it. An update compares two such lists and need not read the game. */
class Listing(val stamp: Long, val files: List<Listed>) {
    fun write(file: File) {
        val next = File(file.path + ".new")
        DataOutputStream(next.outputStream().buffered(1 shl 16)).use { to ->
            to.writeInt(FORMAT)
            to.writeLong(stamp)
            to.writeInt(files.size)
            for (one in files) {
                to.writeUTF(one.path)
                to.writeLong(one.size)
                to.writeLong(one.changed)
                to.writeInt(one.pieces.size)
                for (piece in one.pieces) {
                    to.write(piece.id)
                    to.writeLong(piece.offset)
                    to.writeInt(piece.packed)
                    to.writeInt(piece.size)
                    to.writeInt(piece.checksum)
                }
            }
        }
        if (!next.renameTo(file)) throw IOException("Cannot write the list of files")
    }

    companion object {
        private const val FORMAT = 1
        const val ID = 20

        /** What is written in [file], or null if there is nothing that can be read. */
        fun read(file: File): Listing? = try {
            if (!file.isFile) null else DataInputStream(file.inputStream().buffered(1 shl 16)).use { from ->
                if (from.readInt() != FORMAT) return null
                val stamp = from.readLong()
                Listing(
                    stamp,
                    List(from.readInt()) {
                        Listed(
                            from.readUTF(), from.readLong(), from.readLong(),
                            List(from.readInt()) {
                                Piece(ByteArray(ID).also(from::readFully), from.readLong(), from.readInt(), from.readInt(), from.readInt())
                            },
                        )
                    },
                )
            }
        } catch (e: IOException) {
            null
        }
    }
}

/**
 * Which pieces of a list are on the disk, written down as they get there, so that a download that was
 * cut off goes on without reading what it has. A piece goes by its number in the whole list. What
 * was written before the phone itself went down may be lost, whatever is written here, so the
 * number of its starts, [boot], is kept as well.
 */
class Journal(file: File, stamp: Long, boot: Int) : Closeable {
    private val out = DataOutputStream(FileOutputStream(file).buffered(1 shl 13))

    /** The beginning is written in one go, everything after it at once. */
    private var begun = false

    init {
        out.writeLong(stamp)
        out.writeInt(boot)
    }

    @Synchronized
    fun here(piece: Int) = note(piece)

    /** A file that has to be read to know what is there of it, and once more when that is done. */
    @Synchronized
    fun look(file: Int) = note(-file - 1)

    private fun note(number: Int) {
        out.writeInt(number)
        if (begun) out.flush()
    }

    @Synchronized
    fun begin() {
        begun = true
        out.flush()
    }

    @Synchronized
    override fun close() = out.close()

    /** What a journal says: the numbers of the pieces that are there, and of the files that have to be read. */
    class Said(val pieces: BitSet, val look: BitSet)

    companion object {
        /** Null for a journal that belongs to another list, or to a time before the phone last started. */
        fun read(file: File, stamp: Long, boot: Int): Said? = try {
            if (!file.isFile) null else DataInputStream(file.inputStream().buffered(1 shl 16)).use { from ->
                if (from.readLong() != stamp || from.readInt() != boot) return null
                val said = Said(BitSet(), BitSet())
                try {
                    while (true) {
                        val number = from.readInt()
                        if (number >= 0) said.pieces.set(number) else said.look.flip(-number - 1)
                    }
                } catch (e: EOFException) {
                    // The last one may have been cut short.
                }
                said
            }
        } catch (e: IOException) {
            null
        }
    }
}
