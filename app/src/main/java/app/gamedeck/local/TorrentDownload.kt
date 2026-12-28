package app.gamedeck.local

import java.io.File
import org.libtorrent4j.swig.add_torrent_params
import org.libtorrent4j.swig.byte_vector
import org.libtorrent4j.swig.torrent_status

enum class TorrentState { STOPPED, CHECKING, LOADING, FINISHED, FAILED }

data class TorrentProgress(
    val state: TorrentState,
    val done: Long = 0,
    val total: Long = 0,
    /** Bytes of the files a second. */
    val speed: Int = 0,
    val peers: Int = 0,
    /** Only with [TorrentState.FAILED]. */
    val error: TorrentException.Kind? = null,
)

/**
 * The [chosen] files (their [TorrentFile.index]) of a torrent on their way into [folder]. [resumeFile]
 * is where what is already there is noted; it must not be in [folder]. Once all is loaded the
 * torrent is closed, so nothing is uploaded afterwards. Poll [progress].
 */
class TorrentDownload(
    private val content: TorrentContent,
    private val folder: File,
    private val chosen: Set<Int>,
    private val resumeFile: File,
) {
    @Volatile
    var progress = TorrentProgress(TorrentState.STOPPED, total = wanted().sumOf { it.size })
        private set

    @Volatile
    private var stopping = false
    private var worker: Thread? = null
    private val peers = ArrayList<Pair<String, Int>>()

    @Volatile
    private var newPeers = false

    /** A peer at a plain address, besides those the torrent leads to. */
    fun addPeer(address: String, port: Int) {
        Torrents.endpoint(address to port)
        synchronized(peers) { peers += address to port }
        newPeers = true
    }

    /** Starts, or goes on after [pause] or a failure. */
    @Synchronized
    fun start() {
        if (worker?.isAlive == true) return
        stopping = false
        progress = progress.copy(state = TorrentState.CHECKING, error = null)
        worker = Thread({ run() }, "torrent").apply { start() }
    }

    /** Keeps what is loaded and closes all connections. Blocks for some seconds at most. */
    @Synchronized
    fun pause() {
        stopping = true
        // Waited out even by an interrupted thread: nothing may go while it still writes.
        var interrupted = false
        while (true) {
            try {
                worker?.join()
                break
            } catch (e: InterruptedException) {
                interrupted = true
            }
        }
        if (interrupted) Thread.currentThread().interrupt()
        worker = null
    }

    fun resume() = start()

    fun stop() = pause()

    /** Stops and removes what this download wrote. */
    @Synchronized
    fun delete() {
        pause()
        for (file in content.files) {
            var next: File? = File(folder, file.path)
            next?.delete()
            // The folders it was in, as far as they are empty now.
            next = next?.parentFile
            while (next != null && next != folder && next.delete()) next = next.parentFile
        }
        partFile().delete()
        resumeFile.delete()
        File(resumeFile.path + ".new").delete()
        progress = TorrentProgress(TorrentState.STOPPED, total = wanted().sumOf { it.size })
    }

    private fun wanted() = content.files.filter { it.index in chosen }

    // Where the library puts the parts of pieces that belong to files not chosen.
    private fun partFile() = File(folder, "." + content.hash + ".parts")

    private fun run() {
        try {
            load()
        } catch (e: TorrentException) {
            fail(e.kind)
        } catch (e: Exception) {
            fail(TorrentException.Kind.FAILED)
        }
    }

    private fun fail(kind: TorrentException.Kind) {
        progress = progress.copy(state = TorrentState.FAILED, speed = 0, peers = 0, error = kind)
    }

    private fun load() {
        if (wanted().isEmpty()) throw TorrentException(TorrentException.Kind.BAD_INPUT)
        folder.mkdirs()
        val session = TorrentSession.open(Torrents.native { params() })
        var finished = false
        var failure: TorrentException.Kind? = null
        try {
            var reconnect = 0L
            var save = System.nanoTime() + SAVE_NANOS
            while (!stopping) {
                val status = session.status()
                val error = status.getErrc().value()
                if (error != 0) {
                    failure = if (error == NO_SPACE) TorrentException.Kind.NO_SPACE else TorrentException.Kind.FAILED
                    break
                }
                val state = status.getState()
                val checking = state == torrent_status.state_t.checking_files ||
                    state == torrent_status.state_t.checking_resume_data
                progress = TorrentProgress(
                    if (checking) TorrentState.CHECKING else TorrentState.LOADING,
                    status.getTotal_wanted_done(), status.getTotal_wanted(),
                    status.getDownload_payload_rate(), status.getNum_peers(),
                )
                if (!checking && status.getIs_finished()) {
                    finished = true
                    break
                }
                val now = System.nanoTime()
                if (newPeers || (now > reconnect && status.getNum_peers() == 0)) {
                    newPeers = false
                    reconnect = now + RECONNECT_NANOS
                    session.connect(synchronized(peers) { peers.toList() })
                }
                if (now > save) {
                    save = now + SAVE_NANOS
                    session.requestSave()
                }
                session.drain(resumeFile)
                Thread.sleep(200)
            }
            // At 100% the peers go at once; what is left is only the writing to disk.
            if (finished) session.handle.pause()
            session.save(resumeFile)
        } finally {
            session.close()
        }
        when {
            finished -> complete()
            failure != null -> fail(failure)
            else -> progress = progress.copy(state = TorrentState.STOPPED, speed = 0, peers = 0)
        }
    }

    private fun complete() {
        val files = wanted()
        for (file in files) {
            val target = File(folder, file.path)
            if (file.size == 0L && !target.exists()) {
                target.parentFile?.mkdirs()
                target.createNewFile()
            }
            if (target.length() != file.size) throw TorrentException(TorrentException.Kind.FAILED)
        }
        partFile().delete()
        val total = files.sumOf { it.size }
        progress = TorrentProgress(TorrentState.FINISHED, total, total)
    }

    private fun params(): add_torrent_params {
        val fresh = content.params()
        // Resume data that is damaged or of another torrent is left aside; the files are then checked.
        val kept = runCatching { Torrents.read(resumeFile.readBytes()) }.getOrNull()
            ?.takeIf { it.getInfo_hashes().get_best().to_hex() == content.hash }
        val used = kept ?: fresh
        if (used.ti_ptr() == null) used.set_ti(fresh.ti_ptr())
        used.setSave_path(folder.absolutePath)
        used.setFlags(TorrentSession.flags(used))
        val priorities = ByteArray(content.count)
        for (file in wanted()) priorities[file.index] = DEFAULT_PRIORITY
        used.set_file_priorities(byte_vector(priorities))
        // Piece priorities noted earlier would overrule a new choice of files.
        used.set_piece_priorities(byte_vector())
        // A link's own peers are not lost to what was noted.
        if (used !== fresh) used.setPeers(fresh.getPeers())
        return used
    }

    private companion object {
        const val SAVE_NANOS = 30_000_000_000L
        const val RECONNECT_NANOS = 10_000_000_000L
        const val DEFAULT_PRIORITY: Byte = 4
        const val NO_SPACE = 28
    }
}
