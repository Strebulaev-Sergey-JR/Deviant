package app.gamedeck.play

import app.amphora.sdk.internal.driver.WineDriver

/**
 * When the game's last pictures went to the screen. The driver tells of each only once, so whoever
 * wants to know asks here.
 */
object Frames {
    private const val MOST = 128
    private const val MOST_FRESH = 2048
    private val told = LongArray(MOST)
    private val kept = ArrayDeque<Long>()
    private var fresh = ArrayList<Long>()

    /** Set once the graphics driver is loaded, which is when it can first be asked. */
    @Volatile var ready = false

    /** The times of the pictures shown since this was last asked, for whoever writes them all down. */
    @Synchronized
    fun taken(): List<Long> {
        if (!ready) return emptyList()
        after(Long.MAX_VALUE)
        return fresh.also { fresh = ArrayList() }
    }

    /** The times of the pictures shown after [time], in nanoseconds, oldest first. */
    @Synchronized
    fun after(time: Long): List<Long> {
        val count = WineDriver.wine_drain_presents(told)
        for (i in 0 until count) {
            if (kept.isNotEmpty() && told[i] <= kept.last()) continue
            kept.addLast(told[i])
            // Nobody may be taking them.
            if (fresh.size < MOST_FRESH) fresh.add(told[i])
        }
        while (kept.size > MOST) kept.removeFirst()
        return kept.filter { it > time }
    }

    /** Frames a second over [times], or 0 where there are too few to tell. */
    fun rate(times: List<Long>): Float {
        val passed = if (times.size < 2) 0L else times.last() - times.first()
        return if (passed <= 0) 0f else (times.size - 1) * 1e9f / passed
    }
}
