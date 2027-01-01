package app.gamedeck.play

/**
 * One control on the screen. [x] and [y] are its corner nearest to the start of the screen, in dp from
 * the left and the top edge; negative ones count from the right and the bottom edge, so a control
 * stays under the same thumb on every screen. [does] names a [Press] of a button and a [Steer] of others.
 */
data class Control(
    val kind: Kind,
    val does: String,
    val x: Float,
    val y: Float,
    val width: Float,
    val height: Float,
    val mode: Mode = Mode.HOLD,
) {
    /** A [RADIAL] is a button that opens a ring of others around itself. */
    enum class Kind { BUTTON, STICK, CROSS, RADIAL }

    /** How a button holds: while the finger is on it, until pressed again, or over and over. */
    enum class Mode { HOLD, TOGGLE, TURBO }

    /** Where it begins on a screen so many dp wide or high. */
    fun left(across: Float) = if (x < 0) across + x else x
    fun top(along: Float) = if (y < 0) along + y else y
}

/**
 * Where the controls are before the player moves them. Nothing is nearer to an edge of the screen than
 * [AWAY]: there a phone expects the hand that holds it, and tells of a touch late or not at all.
 */
object ReadyPads {
    /** The smallest screen, in dp, on which none of them cover one another. A smaller one gets them smaller. */
    const val WIDTH = 640f
    const val HEIGHT = 340f

    const val AWAY = 48f

    private fun button(does: String, x: Int, y: Int, width: Int = 46, height: Int = width) =
        Control(Control.Kind.BUTTON, does, x.toFloat(), y.toFloat(), width.toFloat(), height.toFloat())

    private fun stick(does: String, x: Int, y: Int, size: Int) =
        Control(Control.Kind.STICK, does, x.toFloat(), y.toFloat(), size.toFloat(), size.toFloat())

    private fun cross(does: String, x: Int, y: Int, size: Int) =
        Control(Control.Kind.CROSS, does, x.toFloat(), y.toFloat(), size.toFloat(), size.toFloat())

    val PADS = listOf(
        listOf(
            // Both sides alike, and the middle of the screen is the game's.
            stick("LEFT_STICK", 48, -180, 132), stick("RIGHT_STICK", -300, -144, 96), cross("DPAD", 204, -144, 96),
            button("A", -132, -94), button("B", -94, -140), button("X", -170, -140), button("Y", -132, -186),
            button("LB", 48, 92, 68, 36), button("LT", 48, 48, 68, 36), button("RB", -116, 92, 68, 36), button("RT", -116, 48, 68, 36),
            button("BACK", 232, 48, 46, 30), button("START", -278, 48, 46, 30),
            button("L3", 190, -206, 40), button("R3", -230, -206, 40),
        ),
        // Large buttons, for games that need no camera.
        listOf(
            stick("LEFT_STICK", 48, -204, 156), cross("DPAD", 232, -148, 100),
            button("A", -162, -108, 60), button("B", -108, -162, 60), button("X", -216, -162, 60), button("Y", -162, -216, 60),
            button("LB", 142, 48, 84, 42), button("LT", 48, 48, 84, 42), button("RB", -226, 48, 84, 42), button("RT", -132, 48, 84, 42),
            button("BACK", 240, 48, 46, 30), button("START", -286, 48, 46, 30),
        ),
        // A large camera stick with the buttons around it, for shooters.
        listOf(
            stick("LEFT_STICK", 48, -180, 132), stick("RIGHT_STICK", -188, -188, 140), cross("DPAD", 216, -152, 104),
            button("A", -244, -141), button("X", -222, -205), button("Y", -164, -241), button("B", -94, -233),
            button("LB", 142, 48, 84, 40), button("LT", 48, 48, 84, 40), button("RB", -226, 48, 84, 40), button("RT", -132, 48, 84, 40),
            button("BACK", 240, 48, 46, 30), button("START", -286, 48, 46, 30),
            button("L3", 190, -240, 40), button("R3", -280, -252, 40),
        ),
    )

    val KEYS = listOf(
        listOf(
            stick("WASD", 48, -180, 132), stick("ARROWS", -290, -160, 112), cross("ARROWS", 190, -152, 104),
            button("KEYCODE_SPACE", -132, -94), button("KEYCODE_ESCAPE", -94, -140),
            button("KEYCODE_E", -170, -140), button("KEYCODE_R", -132, -186),
            button("KEYCODE_SHIFT_LEFT", 48, 92, 68, 36), button("KEYCODE_Q", 48, 48, 68, 36),
            button("KEYCODE_F", -116, 92, 68, 36), button("KEYCODE_CTRL_LEFT", -116, 48, 68, 36),
            button("KEYCODE_TAB", 132, 48, 46, 30), button("KEYCODE_ENTER", -178, 48, 46, 30),
        ),
        // Arrows and the keys next to them in older games.
        listOf(
            cross("ARROWS", 48, -204, 156),
            button("KEYCODE_Z", -162, -108, 60), button("KEYCODE_X", -108, -162, 60),
            button("KEYCODE_C", -216, -162, 60), button("KEYCODE_SPACE", -162, -216, 60),
            button("KEYCODE_SHIFT_LEFT", 48, 48, 84, 42), button("KEYCODE_ENTER", -132, 48, 84, 42),
            button("KEYCODE_ESCAPE", 148, 48, 46, 30), button("KEYCODE_TAB", -194, 48, 46, 30),
        ),
        // Keyboard and mouse, for shooters.
        listOf(
            stick("WASD", 48, -180, 132), stick("MOUSE", -188, -188, 140),
            button("MOUSE_LEFT", -252, -145, 54), button("MOUSE_RIGHT", -225, -208, 50),
            button("KEYCODE_SPACE", -164, -241), button("KEYCODE_E", -94, -233),
            button("KEYCODE_CTRL_LEFT", 126, 48, 68, 36), button("KEYCODE_SHIFT_LEFT", 48, 48, 68, 36),
            button("KEYCODE_R", -194, 48, 68, 36), button("KEYCODE_F", -116, 48, 68, 36),
            button("KEYCODE_ESCAPE", 204, 48, 46, 30), button("KEYCODE_TAB", -250, 48, 46, 30),
            button("KEYCODE_1", 190, -88, 40), button("KEYCODE_2", 236, -88, 40),
            button("KEYCODE_3", 282, -88, 40), button("KEYCODE_4", 328, -88, 40),
        ),
    )
}
