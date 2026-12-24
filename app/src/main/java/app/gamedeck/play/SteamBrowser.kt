package app.gamedeck.play

import android.os.Process
import java.io.File
import java.io.IOException

/**
 * Steam's browser draws its windows and takes most of its memory, which a game on a small phone
 * needs. Where memory is [needed], it is stopped while a game runs: closed once, and each one Steam
 * starts in its place is paused before it has grown. A paused one looks alive to Steam, so no
 * further one follows. No file of Steam's is touched, and the rest of the client, which the game
 * talks to, runs as ever.
 */
class SteamBrowser(private val game: String, appId: Int, private val needed: () -> Boolean) {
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
        if (!helped) helpers.forEach { Process.sendSignal(it, Process.SIGNAL_KILL) }
        helped = true
        // Stopped again every time: something may have let one go on.
        browsers.forEach { Process.sendSignal(it, if (closed) SIGNAL_STOP else Process.SIGNAL_KILL) }
        if (closed) paused = browsers.toSet()
        if (browsers.isNotEmpty()) closed = true
    }

    private companion object {
        const val BROWSER = "steamwebhelper.exe"

        /** The service that installs things, and the sender of crash reports: no game talks to them. */
        val HELPERS = listOf("steamservice.exe", "crashpad_handler.exe")
        const val SIGNAL_STOP = 19
    }
}
