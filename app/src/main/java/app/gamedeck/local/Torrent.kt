package app.gamedeck.local

import java.io.File
import java.io.IOException
import org.libtorrent4j.TcpEndpoint
import org.libtorrent4j.swig.add_torrent_params
import org.libtorrent4j.swig.byte_vector
import org.libtorrent4j.swig.error_code
import org.libtorrent4j.swig.file_storage
import org.libtorrent4j.swig.int_vector
import org.libtorrent4j.swig.libtorrent
import org.libtorrent4j.swig.string_vector

/** Why a torrent is not read or not loaded. The message never holds a link, an address or a path. */
class TorrentException(val kind: Kind) : IOException(kind.name) {
    enum class Kind { BAD_INPUT, UNSAFE, TOO_BIG, TIMEOUT, CANCELLED, NO_SPACE, FAILED }
}

/** One file of a torrent. [path] has been through [TreeCheck] and is where the file goes in the folder. */
data class TorrentFile(val index: Int, val path: String, val size: Long)

/** A torrent whose files are known. [save] keeps it for [Torrents.restore]. */
class TorrentContent internal constructor(
    private val saved: ByteArray,
    val name: String,
    val files: List<TorrentFile>,
    /** How many files libtorrent counts, the padding ones that are not listed included. */
    internal val count: Int,
    internal val hash: String,
) {
    val totalSize: Long get() = files.sumOf { it.size }

    fun save(): ByteArray = saved.copyOf()

    internal fun params(): add_torrent_params = Torrents.read(saved)
}

/** A magnet link that has been read; [Torrents.fetch] finds out what it holds. */
class Magnet internal constructor(internal val link: String)

/** Reads torrent files and magnet links. Everything here is untrusted. */
object Torrents {
    private const val MAX_TORRENT = 8 * 1024 * 1024
    private const val MAX_LINK = 16 * 1024

    /** The bytes of a .torrent file. */
    fun parse(bytes: ByteArray): TorrentContent {
        if (bytes.isEmpty() || bytes.size > MAX_TORRENT) refuse()
        val params = native {
            val error = error_code()
            val params = add_torrent_params.load_torrent_buffer(byte_vector(bytes), error)
            if (error.value() != 0) refuse()
            noWebRtc(params)
            params
        }
        return content(params)
    }

    /** What [TorrentContent.save] gave. */
    fun restore(saved: ByteArray): TorrentContent = content(native { read(saved) })

    fun magnet(link: String): Magnet {
        val trimmed = link.trim()
        if (trimmed.length > MAX_LINK || !trimmed.startsWith("magnet:?", ignoreCase = true)) refuse()
        native { parsed(trimmed) }
        return Magnet(trimmed)
    }

    /**
     * Asks the peers of a magnet link what it holds; nothing of the files is loaded. Blocks, so not
     * for the main thread. [peers] are tried besides those the link and its trackers lead to.
     */
    fun fetch(
        magnet: Magnet,
        temporary: File,
        timeoutMillis: Long = 120_000,
        peers: List<Pair<String, Int>> = emptyList(),
        cancelled: () -> Boolean = { false },
    ): TorrentContent = TorrentSession.fetch(magnet, temporary, timeoutMillis, peers, cancelled)

    internal fun parsed(link: String): add_torrent_params {
        val error = error_code()
        val params = libtorrent.parse_magnet_uri(link, error)
        if (error.value() != 0) refuse()
        noWebRtc(params)
        return params
    }

    // WebRTC trackers would have a third party's server told of the phone.
    private fun noWebRtc(params: add_torrent_params) {
        val trackers = params.getTrackers()
        if (trackers.any { it.startsWith("ws", ignoreCase = true) }) {
            params.setTrackers(string_vector(trackers.filterNot { it.startsWith("ws", ignoreCase = true) }))
            params.setTracker_tiers(int_vector())
        }
    }

    internal fun read(saved: ByteArray): add_torrent_params {
        val error = error_code()
        val params = libtorrent.read_resume_data_ex(byte_vector(saved), error)
        if (error.value() != 0) refuse()
        return params
    }

    internal fun content(params: add_torrent_params): TorrentContent = native {
        val info = params.ti_ptr()
        if (info == null || !info.is_valid()) refuse()
        val storage = info.layout()
        val files = listed(storage)
        if (files.isEmpty()) refuse()
        // [info] and [storage] live inside [params], which is therefore used last.
        val name = info.name()
        val count = storage.num_files()
        val hash = info.info_hashes().get_best().to_hex()
        val saved = libtorrent.write_resume_data_buf_ex(params)
        TorrentContent(ByteArray(saved.size) { saved[it] }, name, files, count, hash)
    }

    private fun listed(storage: file_storage): List<TorrentFile> {
        val check = TreeCheck()
        val files = ArrayList<TorrentFile>()
        try {
            for (index in 0 until storage.num_files()) {
                if (storage.pad_file_at(index)) continue
                if (storage.file_flags(index).and_(file_storage.flag_symlink).non_zero()) {
                    throw TorrentException(TorrentException.Kind.UNSAFE)
                }
                val size = storage.file_size(index)
                files += TorrentFile(index, check.add(storage.file_path(index), size, false), size)
            }
        } catch (e: TreeException) {
            val tooBig = e.kind == TreeException.Kind.TOO_BIG
            throw TorrentException(if (tooBig) TorrentException.Kind.TOO_BIG else TorrentException.Kind.UNSAFE)
        }
        return files
    }

    internal fun endpoint(peer: Pair<String, Int>) = native {
        if (peer.second !in 1..65535) refuse()
        TcpEndpoint(peer.first, peer.second).swig()
    }

    // What the library throws may quote the input, so only the kind goes on.
    internal fun <T> native(call: () -> T): T = try {
        call()
    } catch (e: RuntimeException) {
        refuse()
    }

    private fun refuse(): Nothing = throw TorrentException(TorrentException.Kind.BAD_INPUT)
}
