package app.gamedeck.play

import app.amphora.sdk.internal.driver.WineDriver

/**
 * When the game's last pictures went to the screen. The driver tells of each only once, so whoever
 * wants to know asks here.
 */
object Frames {
    private const val MOST = 128
    private val told = LongArray(MOST)
    private val kept = ArrayDeque<Long>()

    /** The times of the pictures shown after [time], in nanoseconds, oldest first. */
    @Synchronized
    fun after(time: Long): List<Long> {
        val count = WineDriver.wine_drain_presents(told)
        for (i in 0 until count) if (kept.isEmpty() || told[i] > kept.last()) kept.addLast(told[i])
        while (kept.size > MOST) kept.removeFirst()
        return kept.filter { it > time }
    }

    /** Frames a second over [times], or 0 where there are too few to tell. */
    fun rate(times: List<Long>): Float {
        val passed = if (times.size < 2) 0L else times.last() - times.first()
        return if (passed <= 0) 0f else (times.size - 1) * 1e9f / passed
    }
}
