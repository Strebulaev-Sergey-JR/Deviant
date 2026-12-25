package app.gamedeck.play

import android.content.Context
import android.view.KeyEvent
import android.view.MotionEvent
import app.gamedeck.R
import org.json.JSONArray
import org.json.JSONObject
import java.io.File
import java.io.IOException

/** What a button on the screen can press: a button of the controller, a key, or one of the mouse. */
class Press private constructor(val index: Int, val name: String, val label: String, val kind: Kind, val code: Int) {
    enum class Kind { PAD, LEFT_TRIGGER, RIGHT_TRIGGER, KEY, MOUSE, WHEEL }

    companion object {
        val all: List<Press> = ArrayList<Press>().apply {
            fun put(name: String, label: String, kind: Kind, code: Int) {
                add(Press(size, name, label, kind, code))
            }
            fun key(label: String, code: Int) = put(KeyEvent.keyCodeToString(code), label, Kind.KEY, code)

            // The first fourteen are in the order of their bits, see [PadState].
            listOf("A", "B", "X", "Y", "LB", "RB", "⧉", "☰", "L3", "R3", "↑", "→", "↓", "←").forEachIndexed { bit, label ->
                put(PAD_NAMES[bit], label, Kind.PAD, 1 shl bit)
            }
            put("LT", "LT", Kind.LEFT_TRIGGER, 0)
            put("RT", "RT", Kind.RIGHT_TRIGGER, 0)
            put("MOUSE_LEFT", "", Kind.MOUSE, MotionEvent.BUTTON_PRIMARY)
            put("MOUSE_RIGHT", "", Kind.MOUSE, MotionEvent.BUTTON_SECONDARY)
            put("MOUSE_MIDDLE", "", Kind.MOUSE, MotionEvent.BUTTON_TERTIARY)
            put("WHEEL_UP", "", Kind.WHEEL, 1)
            put("WHEEL_DOWN", "", Kind.WHEEL, -1)
            key("␣", KeyEvent.KEYCODE_SPACE)
            key("Enter", KeyEvent.KEYCODE_ENTER)
            key("Esc", KeyEvent.KEYCODE_ESCAPE)
            key("Tab", KeyEvent.KEYCODE_TAB)
            key("Shift", KeyEvent.KEYCODE_SHIFT_LEFT)
            key("Ctrl", KeyEvent.KEYCODE_CTRL_LEFT)
            key("Alt", KeyEvent.KEYCODE_ALT_LEFT)
            key("↑", KeyEvent.KEYCODE_DPAD_UP)
            key("→", KeyEvent.KEYCODE_DPAD_RIGHT)
            key("↓", KeyEvent.KEYCODE_DPAD_DOWN)
            key("←", KeyEvent.KEYCODE_DPAD_LEFT)
            for (letter in 0..25) key(('A' + letter).toString(), KeyEvent.KEYCODE_A + letter)
            for (digit in 1..9) key(digit.toString(), KeyEvent.KEYCODE_0 + digit)
            key("0", KeyEvent.KEYCODE_0)
            for (number in 1..12) key("F$number", KeyEvent.KEYCODE_F1 + number - 1)
            key("Bksp", KeyEvent.KEYCODE_DEL)
            key("Del", KeyEvent.KEYCODE_FORWARD_DEL)
            key("Ins", KeyEvent.KEYCODE_INSERT)
            key("Home", KeyEvent.KEYCODE_MOVE_HOME)
            key("End", KeyEvent.KEYCODE_MOVE_END)
            key("PgUp", KeyEvent.KEYCODE_PAGE_UP)
            key("PgDn", KeyEvent.KEYCODE_PAGE_DOWN)
            key("Caps", KeyEvent.KEYCODE_CAPS_LOCK)
            key("`", KeyEvent.KEYCODE_GRAVE)
            key("-", KeyEvent.KEYCODE_MINUS)
            key("=", KeyEvent.KEYCODE_EQUALS)
            key("[", KeyEvent.KEYCODE_LEFT_BRACKET)
            key("]", KeyEvent.KEYCODE_RIGHT_BRACKET)
            key(";", KeyEvent.KEYCODE_SEMICOLON)
            key("'", KeyEvent.KEYCODE_APOSTROPHE)
            key(",", KeyEvent.KEYCODE_COMMA)
            key(".", KeyEvent.KEYCODE_PERIOD)
            key("/", KeyEvent.KEYCODE_SLASH)
            key("\\", KeyEvent.KEYCODE_BACKSLASH)
        }

        private val byName = all.associateBy { it.name }

        fun of(name: String): Press? = byName[name]
    }
}

private val PAD_NAMES =
    listOf("A", "B", "X", "Y", "LB", "RB", "BACK", "START", "L3", "R3", "UP", "RIGHT", "DOWN", "LEFT")

/** What a stick or a directional pad moves. [presses] are what it holds down when that is not a stick: up, right, down, left. */
enum class Steer(vararg names: String) {
    LEFT_STICK,
    RIGHT_STICK,
    DPAD("UP", "RIGHT", "DOWN", "LEFT"),
    WASD("KEYCODE_W", "KEYCODE_D", "KEYCODE_S", "KEYCODE_A"),
    ARROWS("KEYCODE_DPAD_UP", "KEYCODE_DPAD_RIGHT", "KEYCODE_DPAD_DOWN", "KEYCODE_DPAD_LEFT"),
    MOUSE;

    val presses: List<Press> = names.map { Press.of(it)!! }

    companion object {
        fun of(name: String) = entries.firstOrNull { it.name == name }
    }
}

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
) {
    enum class Kind { BUTTON, STICK, CROSS }

    val known get() = if (kind == Kind.BUTTON) Press.of(does) != null else Steer.of(does) != null
}

/** Where the controls of the on-screen controller are, for one game. */
data class PadLayout(val controls: List<Control>, val opacity: Int = OPACITY) {
    fun save(context: Context, appId: Int, asKeys: Boolean) {
        val file = file(context, appId, asKeys)
        // A ready one as it is needs no file, and gets better with the app.
        if (this == ready(asKeys).first()) {
            file.delete()
            return
        }
        val list = JSONArray()
        for (control in controls) {
            list.put(
                JSONObject().put("kind", control.kind.name).put("does", control.does)
                    .put("x", control.x.toDouble()).put("y", control.y.toDouble())
                    .put("width", control.width.toDouble()).put("height", control.height.toDouble()),
            )
        }
        file.parentFile?.mkdirs()
        val next = File(file.path + ".new")
        next.writeText(JSONObject().put("opacity", opacity).put("controls", list).toString())
        if (!next.renameTo(file)) throw IOException("could not write $file")
    }

    companion object {
        const val OPACITY = 60

        private fun file(context: Context, appId: Int, asKeys: Boolean) =
            File(context.filesDir, "pads/$appId-${if (asKeys) "keys" else "pad"}.json")

        fun load(context: Context, appId: Int, asKeys: Boolean): PadLayout {
            val file = file(context, appId, asKeys)
            if (!file.isFile) return ready(asKeys).first()
            return try {
                val json = JSONObject(file.readText())
                val list = json.getJSONArray("controls")
                PadLayout(
                    (0 until list.length()).map { list.getJSONObject(it) }.map {
                        Control(
                            Control.Kind.valueOf(it.getString("kind")), it.getString("does"),
                            it.getDouble("x").toFloat(), it.getDouble("y").toFloat(),
                            it.getDouble("width").toFloat(), it.getDouble("height").toFloat(),
                        )
                    }.filter { it.known },
                    json.optInt("opacity", OPACITY),
                )
            } catch (e: Exception) {
                ready(asKeys).first()
            }
        }

        private fun button(does: String, x: Int, y: Int, width: Int = 46, height: Int = width) =
            Control(Control.Kind.BUTTON, does, x.toFloat(), y.toFloat(), width.toFloat(), height.toFloat())

        private fun button(key: Int, x: Int, y: Int, width: Int = 46, height: Int = width) =
            button(KeyEvent.keyCodeToString(key), x, y, width, height)

        private fun stick(does: Steer, x: Int, y: Int, size: Int) =
            Control(Control.Kind.STICK, does.name, x.toFloat(), y.toFloat(), size.toFloat(), size.toFloat())

        private fun cross(does: Steer, x: Int, y: Int, size: Int) =
            Control(Control.Kind.CROSS, does.name, x.toFloat(), y.toFloat(), size.toFloat(), size.toFloat())

        /** The names of the [ready] layouts. */
        fun names(asKeys: Boolean) = if (asKeys) R.array.key_layouts else R.array.pad_layouts

        /** All fit a screen of 640 by 340 dp; smaller ones get them smaller. */
        fun ready(asKeys: Boolean): List<PadLayout> = if (asKeys) KEYS else PADS

        private val PADS = listOf(
            PadLayout(
                listOf(
                    stick(Steer.LEFT_STICK, 30, -168, 132), stick(Steer.RIGHT_STICK, -250, -128, 112), cross(Steer.DPAD, 172, -112, 104),
                    button("A", -92, -70), button("B", -54, -116), button("X", -130, -116), button("Y", -92, -162),
                    button("LB", 24, 62, 68, 36), button("LT", 24, 18, 68, 36), button("RB", -92, 62, 68, 36), button("RT", -92, 18, 68, 36),
                    button("BACK", 108, 18, 46, 30), button("START", -154, 18, 46, 30),
                    button("L3", 172, -156, 40, 34), button("R3", -296, -52, 40, 34),
                ),
            ),
            // Large buttons, for games that need no camera.
            PadLayout(
                listOf(
                    stick(Steer.LEFT_STICK, 24, -188, 156), cross(Steer.DPAD, 192, -108, 100),
                    button("A", -124, -78, 60), button("B", -70, -132, 60), button("X", -178, -132, 60), button("Y", -124, -186, 60),
                    button("LB", 24, 66, 84, 42), button("LT", 24, 18, 84, 42), button("RB", -108, 66, 84, 42), button("RT", -108, 18, 84, 42),
                    button("BACK", 124, 18, 46, 30), button("START", -170, 18, 46, 30),
                ),
            ),
            // A large camera stick with the buttons around it, for shooters.
            PadLayout(
                listOf(
                    stick(Steer.LEFT_STICK, 30, -168, 132), stick(Steer.RIGHT_STICK, -176, -160, 140), cross(Steer.DPAD, 172, -112, 104),
                    button("A", -232, -113), button("X", -202, -186), button("Y", -129, -216), button("B", -58, -186),
                    button("LB", 24, 66, 84, 40), button("LT", 24, 14, 84, 48), button("RB", -108, 66, 84, 40), button("RT", -108, 14, 84, 48),
                    button("BACK", 124, 18, 46, 30), button("START", -170, 18, 46, 30),
                    button("L3", 172, -156, 40, 34), button("R3", -226, -52, 40, 34),
                ),
            ),
        )

        private val KEYS = listOf(
            PadLayout(
                listOf(
                    stick(Steer.WASD, 30, -168, 132), stick(Steer.ARROWS, -250, -128, 112), cross(Steer.ARROWS, 172, -112, 104),
                    button(KeyEvent.KEYCODE_SPACE, -92, -70), button(KeyEvent.KEYCODE_ESCAPE, -54, -116),
                    button(KeyEvent.KEYCODE_E, -130, -116), button(KeyEvent.KEYCODE_R, -92, -162),
                    button(KeyEvent.KEYCODE_SHIFT_LEFT, 24, 62, 68, 36), button(KeyEvent.KEYCODE_Q, 24, 18, 68, 36),
                    button(KeyEvent.KEYCODE_F, -92, 62, 68, 36), button(KeyEvent.KEYCODE_CTRL_LEFT, -92, 18, 68, 36),
                    button(KeyEvent.KEYCODE_TAB, 108, 18, 46, 30), button(KeyEvent.KEYCODE_ENTER, -154, 18, 46, 30),
                ),
            ),
            // Arrows and the keys next to them in older games.
            PadLayout(
                listOf(
                    cross(Steer.ARROWS, 24, -180, 156),
                    button(KeyEvent.KEYCODE_Z, -124, -78, 60), button(KeyEvent.KEYCODE_X, -70, -132, 60),
                    button(KeyEvent.KEYCODE_C, -178, -132, 60), button(KeyEvent.KEYCODE_SPACE, -124, -186, 60),
                    button(KeyEvent.KEYCODE_SHIFT_LEFT, 24, 18, 84, 42), button(KeyEvent.KEYCODE_ENTER, -108, 18, 84, 42),
                    button(KeyEvent.KEYCODE_ESCAPE, 124, 18, 46, 30), button(KeyEvent.KEYCODE_TAB, -170, 18, 46, 30),
                ),
            ),
            // Keyboard and mouse, for shooters.
            PadLayout(
                listOf(
                    stick(Steer.WASD, 30, -168, 132), stick(Steer.MOUSE, -176, -160, 140),
                    button("MOUSE_LEFT", -236, -118, 54), button("MOUSE_RIGHT", -206, -190, 50),
                    button(KeyEvent.KEYCODE_SPACE, -129, -216), button(KeyEvent.KEYCODE_E, -58, -186),
                    button(KeyEvent.KEYCODE_CTRL_LEFT, 24, 62, 68, 36), button(KeyEvent.KEYCODE_SHIFT_LEFT, 24, 18, 68, 36),
                    button(KeyEvent.KEYCODE_R, -92, 62, 68, 36), button(KeyEvent.KEYCODE_F, -92, 18, 68, 36),
                    button(KeyEvent.KEYCODE_ESCAPE, 108, 18, 46, 30), button(KeyEvent.KEYCODE_TAB, -154, 18, 46, 30),
                    button(KeyEvent.KEYCODE_1, 184, -52, 40, 38), button(KeyEvent.KEYCODE_2, 230, -52, 40, 38),
                    button(KeyEvent.KEYCODE_3, 276, -52, 40, 38), button(KeyEvent.KEYCODE_4, 322, -52, 40, 38),
                ),
            ),
        )
    }
}
