package app.gamedeck.play

import android.content.Context
import android.os.Process
import android.os.SystemClock
import app.gamedeck.Savings

/**
 * Steam's browser draws its windows, takes most of its memory and a good part of the processor's
 * time, and nobody sees it while a game plays. So it is stopped then: closed once, and each one Steam
 * starts in its place is paused before it has grown. A paused one looks alive to Steam, so no
 * further one follows. No file of Steam's is touched, and the rest of the client, which the game
 * talks to, runs as ever. What either holds and does not use goes to the disk right away, not only
 * once the game is short of memory.
 */
class SteamBrowser(private val context: Context, private val game: String, appId: Int) {
    /** The ones stopped, which must stay so when the game's programs go on. */
    var paused: Set<Int> = emptySet()
        private set
    private var helped = false
    private val folder = "\\games\\$appId\\"
    private var closed = false

    /** Whether a stopped browser is in its place, so that nothing more is to be expected soon. */
    val settled get() = paused.isNotEmpty()

    /** To be called every few seconds with the programs [running] while the game's desktop lives. */
    fun look(running: List<WineProgram>, signedIn: Boolean) {
        if (!signedIn) return
        var playing = false
        val helpers = ArrayList<Int>()
        val clients = HashSet<Int>()
        val browsers = ArrayList<Int>()
        for (program in running) {
            if (program.name.equals(BROWSER, ignoreCase = true)) browsers.add(program.pid)
            if (program.name.equals(CLIENT, ignoreCase = true)) clients.add(program.pid)
            if (HELPERS.any { program.name.equals(it, ignoreCase = true) }) helpers.add(program.pid)
            // A launcher may hand over to another program of the game's own.
            if (program.name.equals(game, ignoreCase = true) || folder in program.path) playing = true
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
