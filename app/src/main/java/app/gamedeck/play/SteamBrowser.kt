package app.gamedeck.play

import android.os.Process
import java.io.File
import java.io.IOException

/**
 * Steam's browser draws its windows and takes most of its memory, which a game on a small phone
 * needs. While a game runs it is stopped: closed once, and each one Steam starts in its place is
 * paused before it has grown. A paused one looks alive to Steam, so no further one follows. No file
 * of Steam's is touched, and the rest of the client, which the game talks to, runs as ever.
 */
class SteamBrowser(private val game: String) {
    private val paused = HashSet<Int>()
    private var closed = false

    /** To be called every few seconds while the game's desktop lives. */
    fun look(signedIn: Boolean) {
        if (!signedIn) return
        val programs = File("/proc").listFiles().orEmpty().mapNotNull { folder ->
            val pid = folder.name.toIntOrNull() ?: return@mapNotNull null
            val command = try {
                File(folder, "cmdline").readText().split('\u0000')
            } catch (e: IOException) {
                return@mapNotNull null
            }
            val name = command.firstOrNull { it.endsWith(".exe", ignoreCase = true) } ?: return@mapNotNull null
            pid to name.substringAfterLast('\\').substringAfterLast('/').lowercase()
        }
        val browsers = programs.filter { it.second == BROWSER }.map { it.first }
        if (programs.none { it.second == game.lowercase() }) {
            // Steam cannot close down while part of it is paused.
            browsers.filter { it in paused }.forEach { Process.sendSignal(it, Process.SIGNAL_KILL) }
            paused.clear()
            return
        }
        for (pid in browsers) {
            if (!closed) {
                Process.sendSignal(pid, Process.SIGNAL_KILL)
            } else if (paused.add(pid)) {
                Process.sendSignal(pid, SIGNAL_STOP)
            }
        }
        if (browsers.isNotEmpty()) closed = true
    }

    private companion object {
        const val BROWSER = "steamwebhelper.exe"
        const val SIGNAL_STOP = 19
    }
}
