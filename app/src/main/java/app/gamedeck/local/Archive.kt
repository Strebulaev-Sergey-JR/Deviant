package app.gamedeck.local

import java.io.IOException
import java.io.OutputStream
import java.nio.ByteBuffer
import java.nio.charset.CharacterCodingException
import java.nio.charset.Charset
import java.nio.charset.CodingErrorAction

/*
 * zip, 7z, rar and rar5 through libarchive.
 *
 * What does not open, and gives UNSUPPORTED:
 * - RAR 1.5 to 4 solid archives;
 * - RAR 1.4 and older, and what needs RAR 7's dictionaries over 4 GiB;
 * - entries packed with bzip2, zstd, Deflate64 or another method that is not built in.
 * Encrypted archives of every kind give PASSWORD. A rar that stores equal files as references
 * ("rar -oi") gives DAMAGED. A zip split into .z01 parts does not open; a zip or 7z cut into
 * .001, .002 pieces does, as do the volumes of a rar.
 */

/** A file or folder of an archive; [size] is -1 when the archive does not say. */
class ArchiveEntry(val path: String, val size: Long, val directory: Boolean, val encrypted: Boolean)

/** [detail] is libarchive's own words, which can name a file: for tests only, never for a log. */
class ArchiveException(val reason: Reason, val detail: String = "") : IOException(reason.name) {
    enum class Reason { PASSWORD, DAMAGED, UNSUPPORTED, UNSAFE, TOO_BIG }
}

/** Where [Archives.extract] puts what it reads. The paths are already checked. */
interface Sink {
    /** A folder that the archive lists by itself. The folders above a file are not all announced. */
    fun directory(path: String)

    /**
     * The stream for a file, or null to skip it because it is already there. The stream is closed
     * only when the file is whole, so a `close()` can put the file in its place. When reading or
     * writing it fails, or the work is cancelled, [failed] is called instead.
     */
    fun file(path: String, size: Long): OutputStream?

    /** The file of [stream] is not whole and never will be: release it here. */
    fun failed(path: String, stream: OutputStream) {}
}

internal object NativeArchive {
    init {
        System.loadLibrary("gamedeck_archive")
    }

    const val FILE = 0
    const val DIRECTORY = 1

    external fun create(): Long
    external fun open(handle: Long, fds: IntArray): Boolean
    external fun next(handle: Long): Int
    external fun name(handle: Long): ByteArray
    external fun size(handle: Long): Long
    external fun type(handle: Long): Int
    external fun encrypted(handle: Long): Boolean
    external fun read(handle: Long, buffer: ByteArray): Int
    external fun error(handle: Long): String
    external fun close(handle: Long)
}

/**
 * [volumes] are descriptors of files that can be read at any place, in their order; they stay the
 * caller's to close. [cyrillic]: names of a zip that are not UTF-8 are CP866, not CP437.
 * Both functions block and give up with [InterruptedException] when their thread is interrupted.
 */
object Archives {
    private const val BUFFER = 1 shl 20

    /** Everything the archive holds, checked by [TreeCheck]. */
    fun list(volumes: IntArray, cyrillic: Boolean): List<ArchiveEntry> {
        val entries = ArrayList<ArchiveEntry>()
        walk(volumes, cyrillic, TreeCheck()) { _, entry -> entries.add(entry) }
        return entries
    }

    /** Unpacks into [sink]; never gives it more than [maxBytes] of data in all, whatever headers say. */
    fun extract(volumes: IntArray, cyrillic: Boolean, maxBytes: Long, sink: Sink) {
        val buffer = ByteArray(BUFFER)
        var written = 0L
        walk(volumes, cyrillic, TreeCheck(maxBytes = maxBytes)) { handle, entry ->
            if (entry.directory) {
                sink.directory(entry.path)
                return@walk
            }
            if (entry.encrypted) throw ArchiveException(ArchiveException.Reason.PASSWORD)
            val out = sink.file(entry.path, entry.size) ?: return@walk
            var whole = false
            try {
                var length = 0L
                // An empty file is not asked for its data: libarchive fails on one in a solid rar 5
                // (its issue 3662).
                while (entry.size != 0L) {
                    stopIfInterrupted()
                    val count = NativeArchive.read(handle, buffer)
                    if (count < 0) throw failure(handle)
                    if (count == 0) break
                    if (count > maxBytes - written) throw ArchiveException(ArchiveException.Reason.TOO_BIG)
                    if (entry.size >= 0 && count > entry.size - length) throw ArchiveException(ArchiveException.Reason.DAMAGED)
                    out.write(buffer, 0, count)
                    written += count
                    length += count
                }
                if (entry.size >= 0 && length != entry.size) throw ArchiveException(ArchiveException.Reason.DAMAGED)
                whole = true
            } finally {
                if (!whole) sink.failed(entry.path, out)
            }
            out.close()
        }
    }

    private fun walk(volumes: IntArray, cyrillic: Boolean, check: TreeCheck, each: (Long, ArchiveEntry) -> Unit) {
        val handle = NativeArchive.create()
        if (handle == 0L) throw IOException("No memory for the archive")
        try {
            if (!NativeArchive.open(handle, volumes)) throw failure(handle)
            while (true) {
                stopIfInterrupted()
                val result = NativeArchive.next(handle)
                if (result == 0) break
                if (result < 0) throw failure(handle)
                val type = NativeArchive.type(handle)
                if (type != NativeArchive.FILE && type != NativeArchive.DIRECTORY) {
                    throw ArchiveException(ArchiveException.Reason.UNSAFE)
                }
                val directory = type == NativeArchive.DIRECTORY
                val size = if (directory) 0L else NativeArchive.size(handle)
                val path = try {
                    check.add(decode(NativeArchive.name(handle), cyrillic), size, directory)
                } catch (e: TreeException) {
                    throw ArchiveException(
                        if (e.kind == TreeException.Kind.TOO_BIG) ArchiveException.Reason.TOO_BIG
                        else ArchiveException.Reason.UNSAFE,
                    )
                }
                if (path.isEmpty()) continue
                each(handle, ArchiveEntry(path, size, directory, !directory && NativeArchive.encrypted(handle)))
            }
        } finally {
            NativeArchive.close(handle)
        }
    }

    // Only a zip can give names that are not UTF-8, and then its old code page is meant. A name in
    // that code page that also happens to be valid UTF-8 is taken as UTF-8.
    private fun decode(name: ByteArray, cyrillic: Boolean): String = try {
        Charsets.UTF_8.newDecoder()
            .onMalformedInput(CodingErrorAction.REPORT)
            .onUnmappableCharacter(CodingErrorAction.REPORT)
            .decode(ByteBuffer.wrap(name))
            .toString()
    } catch (e: CharacterCodingException) {
        String(name, Charset.forName(if (cyrillic) "IBM866" else "IBM437"))
    }

    private fun stopIfInterrupted() {
        if (Thread.interrupted()) throw InterruptedException()
    }

    private fun failure(handle: Long): ArchiveException {
        val message = NativeArchive.error(handle)
        val reason = when {
            NativeArchive.encrypted(handle) || PASSWORD.containsMatchIn(message) -> ArchiveException.Reason.PASSWORD
            UNSUPPORTED.containsMatchIn(message) -> ArchiveException.Reason.UNSUPPORTED
            else -> ArchiveException.Reason.DAMAGED
        }
        return ArchiveException(reason, message)
    }

    private val PASSWORD = Regex("ncrypt|assphrase")
    private val UNSUPPORTED = Regex("nsupported|not supported|support unavailable|Unknown codec|Unrecognized")
}
