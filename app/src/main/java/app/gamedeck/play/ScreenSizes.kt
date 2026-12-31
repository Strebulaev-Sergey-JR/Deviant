package app.gamedeck.play

import kotlin.math.abs
import kotlin.math.roundToInt

/** How large the game's picture is: the screen divided by [by], or for CLASSIC an old 4:3 size. */
enum class Screen(val by: Float) { AUTO(0f), LOW(2f), HIGH(1.5f), NATIVE(1f), CLASSIC(0f) }

/**
 * The size of the game's desktop on a screen of [width] by [height]. Both sides are divided by the same
 * number, so that the picture keeps the screen's shape, and come out even, as video wants them.
 */
fun pictureSize(width: Int, height: Int, screen: Screen, olderChip: Boolean): Pair<Int, Int> {
    if (screen == Screen.CLASSIC) return 800 to 600
    val by = (if (screen == Screen.AUTO) pickScreen(height, olderChip) else screen).by
    fun side(whole: Int) = (whole / by / 2).roundToInt() * 2
    return side(width) to side(height)
}

/**
 * What [Screen.AUTO] stands for on a screen of so many lines: the division that comes nearest to the lines
 * the chip can draw, as older ones draw fewer points in time. Of two as near, the sharper one.
 */
fun pickScreen(height: Int, olderChip: Boolean): Screen {
    val wanted = if (olderChip) 540 else 720
    return listOf(Screen.NATIVE, Screen.HIGH, Screen.LOW).minBy { abs(height / it.by - wanted) }
}
