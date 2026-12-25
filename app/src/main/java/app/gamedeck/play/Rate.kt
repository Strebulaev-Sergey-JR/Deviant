package app.gamedeck.play

import android.content.Context
import android.hardware.display.DisplayManager
import android.os.SystemClock
import android.view.Display
import app.amphora.sdk.internal.driver.WineDriver
import kotlin.math.abs
import kotlin.math.roundToInt

/**
 * How many pictures a second the screen shows while a game runs. It starts as fast as the screen can
 * go, because a slower one holds back a game that could do more, and shows late what it draws. But a
 * game that keeps a pace of its own, 60 or 30 with most, is smoother and spends less on a screen of the
 * same pace, so the screen is slowed down for it, and sped up again now and then to see whether the
 * game still wants no more.
 */
class Rate(context: Context, private val limit: FrameLimit) {
    private val display = context.getSystemService(DisplayManager::class.java).getDisplay(Display.DEFAULT_DISPLAY)

    /** What the screen can do without changing its resolution. */
    private val modes = display.mode.let { now ->
        display.supportedModes.filter { it.physicalWidth == now.physicalWidth && it.physicalHeight == now.physicalHeight }
    }.ifEmpty { listOf(display.mode) }

    private val fastest = modes.maxOf { it.refreshRate }

    /** What the screen is asked for now. */
    @Volatile var now = limit.value?.toFloatOrNull()?.let(::fitting) ?: fastest
        private set

    /** The same as a mode of the screen, for phones that listen to a window more than to a surface. */
    val mode get() = modes.minByOrNull { abs(it.refreshRate - now) }?.modeId ?: 0

    /** What Windows is told of the screen, once, as the game starts. */
    val forWindows = now.roundToInt()

    private val times = LongArray(FRAMES)
    private var pace = 0f
    private var steady = 0
    private var uneven = 0
    private var asksAt = 0L
    private var patience = FIRST_ASK

    /** The slowest the screen can go and still show every picture of [pace] equally long. */
    private fun fitting(pace: Float): Float = modes.map { it.refreshRate }
        .filter { it > SLOWEST && abs(it / pace - (it / pace).roundToInt()) < 0.02f }.minOrNull() ?: fastest

    /** Frames a second lately, or 0 when there were too few to tell. */
    private fun frames(): Float {
        val count = WineDriver.wine_drain_presents(times)
        val passed = if (count < LEAST_FRAMES) 0L else times[count - 1] - times[0]
        return if (passed <= 0) 0f else (count - 1) * 1e9f / passed
    }

    /** To be called every few seconds. True when the screen is to be asked for something else, see [now]. */
    fun look(): Boolean {
        if (limit != FrameLimit.GAME || fastest < SLOWEST * 1.1f) return false
        val frames = frames()
        if (frames == 0f) return false
        val kept = PACES.firstOrNull { abs(frames - it) < it * 0.025f } ?: 0f
        if (now == fastest) {
            steady = if (kept > 0 && kept == pace) steady + 1 else 0
            pace = kept
            if (steady < STEADY) return false
            val next = fitting(pace)
            if (next == fastest) return false
            now = next
            uneven = 0
            asksAt = SystemClock.elapsedRealtime() + patience
            return true
        }
        uneven = if (kept > 0) 0 else uneven + 1
        // Uneven, it is no pace of the game's own any more.
        if (uneven > 1) patience = FIRST_ASK
        else if (SystemClock.elapsedRealtime() < asksAt) return false
        else patience = minOf(patience * 2, LONGEST_ASK)
        now = fastest
        steady = 0
        return true
    }

    private companion object {
        /** As many as the driver remembers. */
        const val FRAMES = 128
        const val LEAST_FRAMES = 20
        const val SLOWEST = 58f
        const val STEADY = 2
        const val FIRST_ASK = 60_000L
        const val LONGEST_ASK = 900_000L
        val PACES = listOf(60f, 50f, 30f, 25f)
    }
}
