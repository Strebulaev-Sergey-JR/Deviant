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
    /** [APP] is not for the game: it asks the app for something, see [APP_SCREENSHOT] and its neighbours. */
    enum class Kind { PAD, LEFT_TRIGGER, RIGHT_TRIGGER, KEY, MOUSE, WHEEL, APP }

    companion object {
        val all: List<Press> = ArrayList<Press>().apply {
            fun put(name: String, label: String, kind: Kind, code: Int) {
                add(Press(size, name, label, kind, code))
            }
            fun key(label: String, code: Int) = put(KeyEvent.keyCodeToString(code), label, Kind.KEY, code)

            // The first fourteen are in the order of their bits, see [PadState].
            listOf("A", "B", "X", "Y", "LB", "RB", "Back", "Start", "L3", "R3", "↑", "→", "↓", "←").forEachIndexed { bit, label ->
                put(PAD_NAMES[bit], label, Kind.PAD, 1 shl bit)
            }
            put("LT", "LT", Kind.LEFT_TRIGGER, 0)
            put("RT", "RT", Kind.RIGHT_TRIGGER, 0)
            put("MOUSE_LEFT", "", Kind.MOUSE, MotionEvent.BUTTON_PRIMARY)
            put("MOUSE_RIGHT", "", Kind.MOUSE, MotionEvent.BUTTON_SECONDARY)
            put("MOUSE_MIDDLE", "", Kind.MOUSE, MotionEvent.BUTTON_TERTIARY)
            put("MOUSE_BACK", "", Kind.MOUSE, MotionEvent.BUTTON_BACK)
            put("MOUSE_FORWARD", "", Kind.MOUSE, MotionEvent.BUTTON_FORWARD)
            put("WHEEL_UP", "", Kind.WHEEL, 1)
            put("WHEEL_DOWN", "", Kind.WHEEL, -1)
            put("WHEEL_LEFT", "", Kind.WHEEL, -WHEEL_SIDE)
            put("WHEEL_RIGHT", "", Kind.WHEEL, WHEEL_SIDE)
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
            key("R Shift", KeyEvent.KEYCODE_SHIFT_RIGHT)
            key("R Ctrl", KeyEvent.KEYCODE_CTRL_RIGHT)
            key("R Alt", KeyEvent.KEYCODE_ALT_RIGHT)
            for (digit in 0..9) key("Num $digit", KeyEvent.KEYCODE_NUMPAD_0 + digit)
            key("Num /", KeyEvent.KEYCODE_NUMPAD_DIVIDE)
            key("Num *", KeyEvent.KEYCODE_NUMPAD_MULTIPLY)
            key("Num -", KeyEvent.KEYCODE_NUMPAD_SUBTRACT)
            key("Num +", KeyEvent.KEYCODE_NUMPAD_ADD)
            key("Num .", KeyEvent.KEYCODE_NUMPAD_DOT)
            key("Num Enter", KeyEvent.KEYCODE_NUMPAD_ENTER)
            put("GUIDE", "Guide", Kind.PAD, PadState.GUIDE)
            put("APP_SCREENSHOT", "", Kind.APP, APP_SCREENSHOT)
            put("APP_KEYBOARD", "", Kind.APP, APP_KEYBOARD)
            put("APP_PAUSE", "", Kind.APP, APP_PAUSE)
            put("APP_MENU", "", Kind.APP, APP_MENU)
        }

        const val APP_SCREENSHOT = 0
        const val APP_KEYBOARD = 1
        const val APP_PAUSE = 2
        const val APP_MENU = 3

        /** The [code] of the wheel turned sideways is this, to the left with a minus. */
        const val WHEEL_SIDE = 2

        private val byName by lazy { all.associateBy { it.name } }

        fun of(name: String): Press? = byName[name]

        /** The presses a button holds together, "A+B", or those a radial menu offers, "A,B". */
        fun list(does: String): List<Press> = does.split('+', ',').mapNotNull(::of)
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

/** Where the controls of the on-screen controller are, for one game. */
data class PadLayout(val controls: List<Control>, val opacity: Int = OPACITY) {
    fun save(context: Context, appId: Int, asKeys: Boolean) {
        val file = file(context, appId, asKeys)
        // What the game would have anyway needs no file, and a ready one gets better with the app.
        if (this == usual(context, asKeys)) {
            file.delete()
            return
        }
        write(file)
    }

    /** Makes this the controller of every game, those with one of their own too. */
    fun saveForAll(context: Context, asKeys: Boolean) {
        val kind = if (asKeys) "-keys.json" else "-pad.json"
        File(context.filesDir, "pads").listFiles()?.filter { it.name.endsWith(kind) }?.forEach { it.delete() }
        if (this != ready(asKeys).first()) write(all(context, asKeys))
    }

    /** The layout as text, for a file of it and for handing it to somebody else. */
    fun text(): String {
        val list = JSONArray()
        for (control in controls) {
            list.put(
                JSONObject().put("kind", control.kind.name).put("does", control.does)
                    .put("x", control.x.toDouble()).put("y", control.y.toDouble())
                    .put("width", control.width.toDouble()).put("height", control.height.toDouble())
                    .put("mode", control.mode.name),
            )
        }
        return JSONObject().put("opacity", opacity).put("controls", list).toString()
    }

    private fun write(file: File) {
        file.parentFile?.mkdirs()
        val next = File(file.path + ".new")
        next.writeText(text())
        if (!next.renameTo(file)) throw IOException("could not write $file")
    }

    companion object {
        const val OPACITY = 60

        private fun file(context: Context, appId: Int, asKeys: Boolean) =
            File(context.filesDir, "pads/$appId-${if (asKeys) "keys" else "pad"}.json")

        /** Where the controller that the player has put in every game is. */
        private fun all(context: Context, asKeys: Boolean) =
            File(context.filesDir, "pads/all-${if (asKeys) "keys" else "pad"}.json")

        /** What a game without a controller of its own has. */
        private fun usual(context: Context, asKeys: Boolean) = read(all(context, asKeys)) ?: ready(asKeys).first()

        fun load(context: Context, appId: Int, asKeys: Boolean) =
            read(file(context, appId, asKeys)) ?: usual(context, asKeys)

        private fun read(file: File): PadLayout? = try {
            if (file.isFile) parse(file.readText()) else null
        } catch (e: IOException) {
            null
        }

        /** The layout written in [text], or null where there is none. */
        fun parse(text: String): PadLayout? = try {
            val json = JSONObject(text)
            val list = json.getJSONArray("controls")
            PadLayout(
                (0 until list.length()).map { list.getJSONObject(it) }.map {
                    Control(
                        Control.Kind.valueOf(it.getString("kind")), it.getString("does"),
                        it.getDouble("x").toFloat(), it.getDouble("y").toFloat(),
                        it.getDouble("width").toFloat(), it.getDouble("height").toFloat(),
                        Control.Mode.entries.firstOrNull { mode -> mode.name == it.optString("mode") } ?: Control.Mode.HOLD,
                    )
                }.filter(::known),
                json.optInt("opacity", OPACITY),
            ).takeIf { it.controls.isNotEmpty() }
        } catch (e: Exception) {
            null
        }

        private fun profiles(context: Context, asKeys: Boolean) = File(context.filesDir, "pads/named-${if (asKeys) "keys" else "pad"}")

        /** The layouts the player has kept under names of their own. */
        fun kept(context: Context, asKeys: Boolean): List<String> =
            profiles(context, asKeys).listFiles()?.filter { it.name.endsWith(".json") }?.map { it.name.removeSuffix(".json") }?.sorted().orEmpty()

        fun kept(context: Context, asKeys: Boolean, name: String) = read(File(profiles(context, asKeys), "$name.json"))

        fun keep(context: Context, asKeys: Boolean, name: String, layout: PadLayout) {
            val safe = name.replace('/', '-').trim().take(40)
            if (safe.isNotEmpty()) layout.write(File(profiles(context, asKeys), "$safe.json"))
        }

        fun forget(context: Context, asKeys: Boolean, name: String) {
            File(profiles(context, asKeys), "$name.json").delete()
        }

        /** The names of the [ready] layouts. */
        fun names(asKeys: Boolean) = if (asKeys) R.array.key_layouts else R.array.pad_layouts

        fun ready(asKeys: Boolean): List<PadLayout> = if (asKeys) KEYS else PADS

        private val PADS = ReadyPads.PADS.map { PadLayout(it) }
        private val KEYS = ReadyPads.KEYS.map { PadLayout(it) }

        private fun known(control: Control) =
            when (control.kind) {
                Control.Kind.BUTTON -> control.does.split('+').all { Press.of(it) != null }
                Control.Kind.RADIAL -> control.does.split(',').all { Press.of(it) != null }
                else -> Steer.of(control.does) != null
            }
    }
}
