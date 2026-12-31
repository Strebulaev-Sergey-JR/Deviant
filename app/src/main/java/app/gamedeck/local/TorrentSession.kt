package app.gamedeck.local

import java.io.File
import org.libtorrent4j.swig.add_torrent_params
import org.libtorrent4j.swig.alert
import org.libtorrent4j.swig.alert_ptr_vector
import org.libtorrent4j.swig.error_code
import org.libtorrent4j.swig.libtorrent
import org.libtorrent4j.swig.save_resume_data_alert
import org.libtorrent4j.swig.save_resume_data_failed_alert
import org.libtorrent4j.swig.session
import org.libtorrent4j.swig.session_params
import org.libtorrent4j.swig.settings_pack
import org.libtorrent4j.swig.torrent_flags_t
import org.libtorrent4j.swig.torrent_handle
import org.libtorrent4j.swig.torrent_status

/**
 * A libtorrent session with one torrent. It lives only while something is loading, so that nothing
 * listens, asks the DHT or uploads otherwise. Use it from one thread.
 */
internal class TorrentSession private constructor(private val native: session, val handle: torrent_handle) {
    private val alerts = alert_ptr_vector()

    fun status(): torrent_status = handle.status()

    fun connect(peers: List<Pair<String, Int>>) {
        for (peer in peers) handle.connect_peer(Torrents.endpoint(peer))
    }

    /** Takes the alerts that came in; resume data among them goes to [resume]. True if it was answered. */
    fun drain(resume: File?): Boolean {
        var answered = false
        native.pop_alerts(alerts)
        for (index in 0 until alerts.size) {
            val next = alerts[index]
            when (next.type()) {
                save_resume_data_alert.alert_type -> {
                    answered = true
                    if (resume != null) {
                        val data = libtorrent.write_resume_data_buf_ex(
                            alert.cast_to_save_resume_data_alert(next).getParams(),
                        )
                        write(resume, ByteArray(data.size) { data[it] })
                    }
                }
                save_resume_data_failed_alert.alert_type -> answered = true
            }
        }
        return answered
    }

    /** Writes what is loaded to disk and notes it in [resume]. */
    fun save(resume: File) {
        drain(resume)
        handle.save_resume_data(torrent_handle.save_info_dict.or_(torrent_handle.flush_disk_cache))
        val until = System.nanoTime() + 10_000_000_000L
        while (!drain(resume) && System.nanoTime() < until) Thread.sleep(50)
    }

    fun requestSave() = handle.save_resume_data(torrent_handle.save_info_dict)

    /** Blocks until the library has closed its files and sockets. */
    fun close() = native.delete()

    private fun write(file: File, data: ByteArray) {
        // A failure here only costs a check of the files at the next start.
        runCatching {
            val fresh = File(file.path + ".new")
            fresh.writeBytes(data)
            if (!fresh.renameTo(file)) fresh.delete()
        }
    }

    companion object {
        fun open(params: add_torrent_params): TorrentSession {
            val settings = settings_pack()
            for (off in listOf(
                settings_pack.bool_types.enable_upnp,
                settings_pack.bool_types.enable_natpmp,
                settings_pack.bool_types.enable_lsd,
                settings_pack.bool_types.seeding_outgoing_connections,
            )) settings.set_bool(off.swigValue(), false)
            settings.set_bool(settings_pack.bool_types.enable_dht.swigValue(), true)
            settings.set_int(settings_pack.int_types.stop_tracker_timeout.swigValue(), 1)
            settings.set_int(
                settings_pack.int_types.alert_mask.swigValue(),
                alert.error_notification.or_(alert.storage_notification).or_(alert.status_notification).to_int(),
            )
            val native = session(session_params(settings))
            val error = error_code()
            val handle = native.add_torrent(params, error)
            if (error.value() != 0 || !handle.is_valid()) {
                native.delete()
                throw TorrentException(TorrentException.Kind.FAILED)
            }
            return TorrentSession(native, handle)
        }

        /**
         * The flags of a torrent that is run by hand: neither queued nor paused by the library. Nor
         * held from loading: what [fetch] asks a link's list with is noted down with the list, and in
         * that mode the library asks for no piece and drops those who have them all.
         */
        fun flags(params: add_torrent_params): torrent_flags_t = params.getFlags()
            .and_(
                libtorrent.getAuto_managed().or_(libtorrent.getPaused())
                    .or_(libtorrent.getUpload_mode()).or_(libtorrent.getDefault_dont_download()).inv(),
            )
            .or_(libtorrent.getDisable_lsd())

        fun fetch(
            magnet: Magnet,
            temporary: File,
            timeoutMillis: Long,
            peers: List<Pair<String, Int>>,
            cancelled: () -> Boolean,
        ): TorrentContent {
            temporary.mkdirs()
            val params = Torrents.native { Torrents.parsed(magnet.link) }
            params.setSave_path(temporary.absolutePath)
            params.setFlags(
                flags(params).or_(libtorrent.getUpload_mode()).or_(libtorrent.getDefault_dont_download()),
            )
            val session = open(params)
            try {
                session.connect(peers)
                val until = System.nanoTime() + timeoutMillis * 1_000_000
                var next = 0L
                while (!session.status().getHas_metadata()) {
                    if (cancelled()) throw TorrentException(TorrentException.Kind.CANCELLED)
                    val now = System.nanoTime()
                    if (now > until) throw TorrentException(TorrentException.Kind.TIMEOUT)
                    if (now > next) {
                        next = now + 10_000_000_000L
                        if (session.status().getNum_peers() == 0) session.connect(peers)
                    }
                    session.drain(null)
                    Thread.sleep(200)
                }
                params.set_ti(session.handle.torrent_file_ptr())
                return Torrents.content(params)
            } finally {
                session.close()
            }
        }
    }
}
