package app.gamedeck.local

import android.app.Activity
import android.app.AlertDialog
import android.net.ConnectivityManager
import android.net.Uri
import android.os.StatFs
import android.view.View
import android.widget.EditText
import android.widget.TextView
import app.gamedeck.R
import app.gamedeck.WindowsRuntime
import app.gamedeck.showFullscreen
import app.gamedeck.size
import app.gamedeck.toast
import java.io.File
import java.io.IOException
import java.util.concurrent.atomic.AtomicBoolean
import kotlin.concurrent.thread

/**
 * The questions on the way from a .torrent file or a magnet link to a job: which files, under what
 * name, and over which network. [started] is told once the loading has begun.
 */
class TorrentFlow(private val activity: Activity, private val started: () -> Unit) {
    /** The link or the file's address that is being asked about. Kept across a new screen. */
    var asked: String? = null
        private set

    /** "Add by link": the player pastes a magnet link. */
    fun paste() {
        val view = activity.layoutInflater.inflate(R.layout.own_add, null)
        val link = view.findViewById<EditText>(R.id.own_name)
        link.setHint(R.string.own_magnet)
        link.filters = arrayOf()
        link.inputType = android.text.InputType.TYPE_CLASS_TEXT or android.text.InputType.TYPE_TEXT_VARIATION_URI
        view.findViewById<View>(R.id.own_size).visibility = View.GONE
        AlertDialog.Builder(activity)
            .setTitle(R.string.own_magnet)
            .setView(view)
            .setPositiveButton(R.string.own_continue) { _, _ -> open(link.text.toString().trim()) }
            .setNegativeButton(android.R.string.cancel, null)
            .showFullscreen()
    }

    /**
     * A magnet link, or the address of a .torrent file. Untrusted: read and checked before anything.
     * With [ask] the player is told what a link shows to others even if they were told before: a web
     * page or another app must not get the phone to connect anywhere without a yes.
     */
    fun open(source: String, ask: Boolean = false) {
        if (ImportJob.current(activity) != null) return activity.toast(R.string.own_busy)
        asked = source
        if (!source.startsWith("magnet:", ignoreCase = true)) return look(source, mobile = false)
        // Asking the peers for the list already shows them this phone.
        warn(ask) { network { mobile -> look(source, mobile) } }
    }

    /** Reads the file, or asks for the list behind the link. */
    private fun look(source: String, mobile: Boolean) {
        val app = activity.applicationContext
        val cancelled = AtomicBoolean()
        val waiting = AlertDialog.Builder(activity)
            .setMessage(R.string.own_torrent_reading)
            .setNegativeButton(android.R.string.cancel) { _, _ -> cancelled.set(true) }
            .setOnCancelListener { cancelled.set(true) }
            .showFullscreen()
        val connectivity = activity.getSystemService(ConnectivityManager::class.java)
        fun given() = cancelled.get() || activity.isDestroyed
        // Without a yes to mobile data a link is not asked about over it.
        fun held() = !mobile && connectivity.isActiveNetworkMetered
        fun say(words: Int) = activity.runOnUiThread { waiting.setMessage(activity.getText(words)) }
        fun fetch(): TorrentContent {
            val magnet = Torrents.magnet(source)
            while (true) {
                if (held()) {
                    say(R.string.download_waiting)
                    while (held() && !given()) Thread.sleep(500)
                    say(R.string.own_torrent_reading)
                }
                if (given()) throw TorrentException(TorrentException.Kind.CANCELLED)
                val temporary = File(app.cacheDir, "magnet-${System.nanoTime()}")
                try {
                    return Torrents.fetch(magnet, temporary, cancelled = { given() || held() })
                } catch (e: TorrentException) {
                    // Given up only because Wi-Fi went: it waits for it again.
                    if (e.kind != TorrentException.Kind.CANCELLED || given()) throw e
                } finally {
                    temporary.deleteRecursively()
                }
            }
        }
        thread(name = "torrent-list") {
            val found = runCatching {
                if (source.startsWith("magnet:", ignoreCase = true)) fetch() else Torrents.parse(read(Uri.parse(source)))
            }
            activity.runOnUiThread {
                if (activity.isDestroyed) return@runOnUiThread
                waiting.dismiss()
                if (cancelled.get()) {
                    asked = null
                    return@runOnUiThread
                }
                found.onSuccess { files(it, mobile) }.onFailure(::refuse)
            }
        }
    }

    private fun read(source: Uri): ByteArray =
        activity.contentResolver.openInputStream(source)!!.use { from ->
            val bytes = java.io.ByteArrayOutputStream()
            val buffer = ByteArray(1 shl 16)
            while (bytes.size() <= MOST) {
                val count = from.read(buffer)
                if (count < 0) break
                bytes.write(buffer, 0, count)
            }
            if (bytes.size() > MOST) throw TorrentException(TorrentException.Kind.BAD_INPUT)
            bytes.toByteArray()
        }

    private fun refuse(why: Throwable) {
        asked = null
        val words = when ((why as? TorrentException)?.kind) {
            TorrentException.Kind.TIMEOUT -> R.string.own_error_torrent_silent
            TorrentException.Kind.UNSAFE, TorrentException.Kind.TOO_BIG -> R.string.own_error_unsafe
            else -> R.string.own_error_torrent
        }
        AlertDialog.Builder(activity).setMessage(words).setPositiveButton(R.string.close, null).showFullscreen()
    }

    private fun give() {
        asked = null
    }

    /** Which of its files. */
    private fun files(content: TorrentContent, mobile: Boolean) {
        // A list that nobody would read through is taken whole.
        if (content.files.size == 1 || content.files.size > LISTED) return name(content, content.files, mobile)
        val chosen = BooleanArray(content.files.size) { true }
        AlertDialog.Builder(activity)
            .setTitle(R.string.own_torrent_files)
            .setMultiChoiceItems(
                content.files.map { "${it.path.substringAfter('/')} · ${activity.size(it.size)}" }.toTypedArray(), chosen,
            ) { _, which, on -> chosen[which] = on }
            .setPositiveButton(R.string.own_continue) { _, _ ->
                val files = content.files.filterIndexed { i, _ -> chosen[i] }
                if (files.isEmpty()) give() else name(content, files, mobile)
            }
            .setNegativeButton(android.R.string.cancel) { _, _ -> give() }
            .setOnCancelListener { give() }
            .showFullscreen()
    }

    private fun name(content: TorrentContent, files: List<TorrentFile>, allowed: Boolean) {
        val total = files.sumOf { it.size }
        val free = StatFs(activity.filesDir.path).availableBytes - WindowsRuntime.missing(activity)
        val view = activity.layoutInflater.inflate(R.layout.own_add, null)
        val name = view.findViewById<EditText>(R.id.own_name)
        name.setText(OwnRules.name(content.name))
        view.findViewById<TextView>(R.id.own_size).text =
            activity.getString(R.string.own_size, activity.size(total), activity.size(free.coerceAtLeast(0)))
        AlertDialog.Builder(activity)
            .setTitle(R.string.own_add)
            .setView(view)
            .setPositiveButton(R.string.own_add_do) { _, _ ->
                val called = name.text.toString().trim().ifEmpty { OwnRules.name(content.name) }
                // For a link both were asked before the list was.
                if (allowed || asked?.startsWith("magnet:", ignoreCase = true) == true) {
                    start(content, files, called, total, allowed)
                } else {
                    warn { network { mobile -> start(content, files, called, total, mobile) } }
                }
            }
            .setNegativeButton(android.R.string.cancel) { _, _ -> give() }
            .setOnCancelListener { give() }
            .showFullscreen()
    }

    /** Said once: what loading a torrent shows to others. */
    private fun warn(again: Boolean = false, then: () -> Unit) {
        val prefs = activity.getSharedPreferences("own", Activity.MODE_PRIVATE)
        if (!again && prefs.getBoolean("torrent_told", false)) return then()
        AlertDialog.Builder(activity)
            .setMessage(R.string.own_torrent_warning)
            .setPositiveButton(R.string.own_continue) { _, _ ->
                prefs.edit().putBoolean("torrent_told", true).apply()
                then()
            }
            .setNegativeButton(android.R.string.cancel) { _, _ -> give() }
            .setOnCancelListener { give() }
            .showFullscreen()
    }

    private fun network(then: (mobile: Boolean) -> Unit) {
        if (!activity.getSystemService(ConnectivityManager::class.java).isActiveNetworkMetered) return then(false)
        AlertDialog.Builder(activity)
            .setMessage(R.string.own_torrent_mobile)
            .setPositiveButton(R.string.use_mobile_data) { _, _ -> then(true) }
            .setNeutralButton(R.string.own_torrent_wifi) { _, _ -> then(false) }
            .setNegativeButton(android.R.string.cancel) { _, _ -> give() }
            .setOnCancelListener { give() }
            .showFullscreen()
    }

    private fun start(content: TorrentContent, files: List<TorrentFile>, name: String, total: Long, mobile: Boolean) {
        give()
        val app = activity.applicationContext
        if (ImportJob.current(app) != null) return activity.toast(R.string.own_busy)
        try {
            val job = ImportJob.create(app, ImportJob.TORRENT, emptyList(), name).copy(size = total, mobile = mobile)
            job.folder(app).mkdirs()
            File(job.folder(app), ImportJob.CONTENT).writeBytes(content.save())
            File(job.folder(app), ImportJob.CHOSEN).writeText(files.joinToString(",") { it.index.toString() })
            ImportJob.save(app, job)
        } catch (e: IOException) {
            // A phone without room for even these.
            ImportJob.end(app)
            return refuse(e)
        }
        ImportService.start(app)
        started()
    }

    private companion object {
        /** No .torrent file is larger. */
        const val MOST = 8 * 1024 * 1024
        const val LISTED = 500
    }
}
