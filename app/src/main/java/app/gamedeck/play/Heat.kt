package app.gamedeck.play

import android.content.Context
import android.os.PowerManager
import android.os.SystemClock

/**
 * Whether the phone is so warm that it is about to slow its chips down, which shows as a game that
 * stutters. Asking less of it before that keeps the pace even.
 */
class Heat(context: Context) {
    private val power = context.getSystemService(PowerManager::class.java)
    private var hot = false
    private var since = 0L
    /** Of the way to where Android calls the heat severe. A phone that does not tell stays at 0. */
    private var headroom = 0f

    /** To be called every few seconds. */
    fun look(): Boolean {
        // There is no answer to a question asked too soon after the last.
        power.getThermalHeadroom(AHEAD).let { if (!it.isNaN()) headroom = it }
        val now = SystemClock.elapsedRealtime()
        val next = judge(hot, power.currentThermalStatus, headroom)
        // What is asked of the phone does not go back and forth with every look.
        if (next != hot && (next || now - since > AT_LEAST)) {
            hot = next
            since = now
        }
        return hot
    }

    companion object {
        private const val AHEAD = 10
        private const val WARM = 0.95f
        private const val COOL = 0.85f
        private const val AT_LEAST = 120_000L

        /** [status] is one of [PowerManager]'s. Once [hot], it takes clearly less to count as cool again. */
        fun judge(hot: Boolean, status: Int, headroom: Float): Boolean = when {
            status >= PowerManager.THERMAL_STATUS_MODERATE || headroom >= WARM -> true
            headroom >= COOL || status > PowerManager.THERMAL_STATUS_LIGHT -> hot
            else -> false
        }
    }
}
