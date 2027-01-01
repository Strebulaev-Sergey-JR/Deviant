package app.gamedeck.play

import java.io.File
import java.io.IOException

/**
 * Whether a game has stopped answering: the player keeps pressing, and for half a minute the game's
 * programs all but do not run. That is how threads look that wait for one another for ever. A game
 * that spins instead is not told apart from one that works.
 */
class Hang {
    @Volatile private var presses = 0
    private var since = 0L
    private var last = 0L
    private var ticks = -1L

    fun pressed() {
        presses++
    }

    /** The player was away: what came before says nothing. */
    fun rest() {
        ticks = -1
    }

    /** To be called every few seconds while the game is on the screen. [now] is in milliseconds. */
    fun look(now: Long, programs: List<WineProgram>): Boolean {
        val total = programs.filter { it.name.lowercase() !in Course.BESIDE }.sumOf { used(it.pid) }
        val before = ticks
        val passed = now - last
        ticks = total
        last = now
        // A hundredth of a second is a tick: this is a twentieth of one core.
        if (before < 0 || total <= 0 || passed > LONGEST_STEP || (total - before) * 10 > passed / BUSY) {
            since = now
            presses = 0
            return false
        }
        return now - since >= STILL && presses >= PRESSES
    }

    private fun used(pid: Int): Long = try {
        // After the name in brackets the state comes first; the two times are the 12th and 13th.
        val counted = File("/proc/$pid/stat").readText().substringAfterLast(") ").split(' ')
        (counted.getOrNull(11)?.toLongOrNull() ?: 0L) + (counted.getOrNull(12)?.toLongOrNull() ?: 0L)
    } catch (e: IOException) {
        0
    }

    private companion object {
        const val BUSY = 20
        const val STILL = 30_000L
        const val LONGEST_STEP = 20_000L
        const val PRESSES = 4
    }
}
