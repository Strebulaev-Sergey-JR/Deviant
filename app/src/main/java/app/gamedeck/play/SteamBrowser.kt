package app.gamedeck.play

import android.content.Context
import android.os.Process
import android.os.SystemClock
import app.gamedeck.Savings
import java.io.File
import java.io.IOException

/**
 * Steam's browser draws its windows and takes most of its memory, which a game on a small phone
 * needs. Where memory is [needed], it is stopped while a game runs: closed once, and each one Steam
 * starts in its place is paused before it has grown. A paused one looks alive to Steam, so no
 * further one follows. No file of Steam's is touched, and the rest of the client, which the game
 * talks to, runs as ever. What either holds and does not use goes to the disk right away, not only
 * once the game is short of memory.
 */
class SteamBrowser(private val context: Context, private val game: String, appId: Int, private val needed: () -> Boolean) {
    /** The ones stopped, which must stay so when the game's programs go on. */
    var paused: Set<Int> = emptySet()
        private set
    private var helped = false
    private val folder = "\\games\\$appId\\"
    private var closed = false

    /** To be called every few seconds while the game's desktop lives. */
    fun look(signedIn: Boolean) {
        // Once stopped it stays so: coming and going would cost more than it saves.
        if (!signedIn || !closed && !needed()) return
        var playing = false
        val helpers = ArrayList<Int>()
        val clients = HashSet<Int>()
        val browsers = ArrayList<Int>()
        for (entry in File("/proc").listFiles().orEmpty()) {
            val pid = entry.name.toIntOrNull() ?: continue
            val command = try {
                File(entry, "cmdline").readText().split('\u0000')
            } catch (e: IOException) {
                continue
            }
            val path = command.firstOrNull { it.endsWith(".exe", ignoreCase = true) } ?: continue
            val name = path.substringAfterLast('\\').substringAfterLast('/')
            if (name.equals(BROWSER, ignoreCase = true)) browsers.add(pid)
            if (name.equals(CLIENT, ignoreCase = true)) clients.add(pid)
            if (HELPERS.any { name.equals(it, ignoreCase = true) }) helpers.add(pid)
            // A launcher may hand over to another program of the game's own.
            if (name.equals(game, ignoreCase = true) || folder in path) playing = true
        }
        if (!playing) {
            // Steam cannot close down while part of it is paused.
            browsers.filter { it in paused }.forEach { Process.sendSignal(it, Process.SIGNAL_KILL) }
            paused = emptySet()
            return
        }
        // Closed once as the game begins; one that Steam needs, it starts again itself.
        if (!helped) {
            helpers.forEach { Process.sendSignal(it, Process.SIGNAL_KILL) }
            WinePrograms.rest(clients)
        }
        helped = true
        if (closed) {
            // A stopped one could not answer. What it still does in this moment it would do anyway.
            val fresh = browsers.toSet() - paused
            if (fresh.isNotEmpty()) {
                val before = Savings.rests(context).filterKeys { it in fresh }
                WinePrograms.rest(fresh)
                val latest = SystemClock.elapsedRealtime() + LONGEST_REST
                do Thread.sleep(REST_TIME) while (!Savings.rested(context, before) && SystemClock.elapsedRealtime() < latest)
            }
        }
        // Stopped again every time: something may have let one go on.
        browsers.forEach { Process.sendSignal(it, if (closed) SIGNAL_STOP else Process.SIGNAL_KILL) }
        if (closed) paused = browsers.toSet()
        if (browsers.isNotEmpty()) closed = true
    }

    private companion object {
        const val BROWSER = "steamwebhelper.exe"
        const val CLIENT = "steam.exe"

        /** Enough to put away what a browser that has just started has. */
        const val REST_TIME = 1_000L
        const val LONGEST_REST = 10_000L

        /** The service that installs things, and the sender of crash reports: no game talks to them. */
        val HELPERS = listOf("steamservice.exe", "crashpad_handler.exe")
        const val SIGNAL_STOP = 19
    }
}
