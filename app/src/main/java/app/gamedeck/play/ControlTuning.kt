package app.gamedeck.play

import android.app.Activity
import app.gamedeck.R
import app.gamedeck.choose

/** One of the finer things about controls: what it is called, what it can be, and what it is. */
private class Fine(
    val name: Int,
    val words: List<String>,
    val now: (GameSettings) -> Int,
    val changed: (GameSettings, Int) -> GameSettings,
)

private val DEAD_ZONES = listOf(-1, 0, 5, 10, 15, 20, 30, 40)
private val GYRO_SPEEDS = listOf(50, 75, 100, 125, 150, 200, 300)
private val RUMBLES = listOf(25, 50, 75, 100)
private val GYRO_BUTTONS = listOf("", "LB", "RB", "RT", "L3", "R3")

private fun fine(activity: Activity): List<Fine> {
    fun words(array: Int) = activity.resources.getStringArray(array).asList()
    fun percent(value: Int) = activity.getString(R.string.percent, value)
    val switch = words(R.array.off_on)
    val inverted = words(R.array.invert_ways)
    val zones = DEAD_ZONES.map { if (it < 0) activity.getString(R.string.automatic) else percent(it) }
    val buttons = GYRO_BUTTONS.map { it.ifEmpty { activity.getString(R.string.gyro_usual_button) } }
    fun on(value: Boolean) = if (value) 1 else 0
    return listOf(
        Fine(R.string.swap_sticks, switch, { on(it.swapSticks) }) { s, i -> s.copy(swapSticks = i == 1) },
        Fine(R.string.invert_camera, inverted, { it.invertCamera.ordinal }) { s, i -> s.copy(invertCamera = Invert.entries[i]) },
        Fine(R.string.invert_move, inverted, { it.invertMove.ordinal }) { s, i -> s.copy(invertMove = Invert.entries[i]) },
        Fine(R.string.stick_curve, words(R.array.stick_curves), { it.curve.ordinal }) { s, i -> s.copy(curve = Curve.entries[i]) },
        Fine(R.string.pad_dead_left, zones, { DEAD_ZONES.indexOf(it.padDeadLeft) }) { s, i -> s.copy(padDeadLeft = DEAD_ZONES[i]) },
        Fine(R.string.pad_dead_right, zones, { DEAD_ZONES.indexOf(it.padDeadRight) }) { s, i -> s.copy(padDeadRight = DEAD_ZONES[i]) },
        Fine(R.string.gyro_speed, GYRO_SPEEDS.map(::percent), { GYRO_SPEEDS.indexOf(it.tiltSpeed) }) { s, i -> s.copy(tiltSpeed = GYRO_SPEEDS[i]) },
        Fine(R.string.gyro_button, buttons, { GYRO_BUTTONS.indexOf(it.tiltButton) }) { s, i -> s.copy(tiltButton = GYRO_BUTTONS[i]) },
        Fine(R.string.gyro_moves, words(R.array.gyro_targets), { it.gyroMoves.ordinal }) { s, i -> s.copy(gyroMoves = GyroMoves.entries[i]) },
        Fine(R.string.relative_mouse, switch, { on(it.relativeMouse) }) { s, i -> s.copy(relativeMouse = i == 1) },
        Fine(R.string.button_buzz, words(R.array.buzz_levels), { it.buzz.ordinal }) { s, i -> s.copy(buzz = Buzz.entries[i]) },
        Fine(R.string.rumble_strength, RUMBLES.map(::percent), { RUMBLES.indexOf(it.rumbleStrength) }) { s, i ->
            s.copy(rumbleStrength = RUMBLES[i])
        },
        Fine(R.string.screen_player, switch, { on(it.screenPlayer) }) { s, i -> s.copy(screenPlayer = i == 1) },
        Fine(R.string.menu_button_pad, words(R.array.menu_buttons), { it.menuButton.ordinal }) { s, i ->
            s.copy(menuButton = MenuButton.entries[i])
        },
        Fine(R.string.meter_corner, words(R.array.corners), { it.meterCorner.ordinal }) { s, i -> s.copy(meterCorner = Corner.entries[i]) },
    )
}

/** First which thing, then what it is to be; the list comes back until the player closes it. */
fun chooseTuning(activity: Activity, settings: () -> GameSettings, changed: (GameSettings) -> Unit) {
    val all = fine(activity)
    val now = settings()
    val words = all.map { activity.getString(it.name) }
    val values = all.map { it.words.getOrElse(it.now(now)) { "" } }
    activity.choose(activity.getString(R.string.control_tuning), words, -1, values) { which ->
        val one = all[which]
        activity.choose(words[which], one.words, one.now(settings())) {
            changed(one.changed(settings(), it))
            chooseTuning(activity, settings, changed)
        }
    }
}
