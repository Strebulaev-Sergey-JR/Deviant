package app.gamedeck.play

import android.annotation.SuppressLint
import android.content.Context
import android.view.Gravity
import android.view.KeyEvent
import android.widget.Button
import android.widget.HorizontalScrollView
import android.widget.LinearLayout
import app.gamedeck.R
import app.gamedeck.px

/**
 * The keys of a computer that a phone's keyboard lacks, in one row that scrolls. Ctrl, Alt and Shift
 * stay down until pressed again, so that they can be held with a letter typed below.
 */
@SuppressLint("ViewConstructor")
class KeyRow(context: Context, private val send: (action: Int, keyCode: Int, meta: Int) -> Unit) : HorizontalScrollView(context) {
    /** The held ones, with what each adds to the keys pressed with it. */
    private val held = LinkedHashMap<Int, Int>()
    private val meta get() = held.values.fold(0) { all, one -> all or one }

    init {
        setBackgroundColor(0xE6101820.toInt())
        val row = LinearLayout(context)
        key(row, "Esc", KeyEvent.KEYCODE_ESCAPE)
        key(row, "Tab", KeyEvent.KEYCODE_TAB)
        sticky(row, "Shift", KeyEvent.KEYCODE_SHIFT_LEFT, KeyEvent.META_SHIFT_ON or KeyEvent.META_SHIFT_LEFT_ON)
        sticky(row, "Ctrl", KeyEvent.KEYCODE_CTRL_LEFT, KeyEvent.META_CTRL_ON or KeyEvent.META_CTRL_LEFT_ON)
        sticky(row, "Alt", KeyEvent.KEYCODE_ALT_LEFT, KeyEvent.META_ALT_ON or KeyEvent.META_ALT_LEFT_ON)
        key(row, "←", KeyEvent.KEYCODE_DPAD_LEFT)
        key(row, "↑", KeyEvent.KEYCODE_DPAD_UP)
        key(row, "↓", KeyEvent.KEYCODE_DPAD_DOWN)
        key(row, "→", KeyEvent.KEYCODE_DPAD_RIGHT)
        for (number in 1..12) key(row, "F$number", KeyEvent.KEYCODE_F1 + number - 1)
        key(row, "Del", KeyEvent.KEYCODE_FORWARD_DEL)
        key(row, "Ins", KeyEvent.KEYCODE_INSERT)
        key(row, "Home", KeyEvent.KEYCODE_MOVE_HOME)
        key(row, "End", KeyEvent.KEYCODE_MOVE_END)
        key(row, "PgUp", KeyEvent.KEYCODE_PAGE_UP)
        key(row, "PgDn", KeyEvent.KEYCODE_PAGE_DOWN)
        addView(row)
    }

    private fun button(row: LinearLayout, label: String): Button = Button(context).apply {
        text = label
        isAllCaps = false
        // The keyboard stays with the game.
        isFocusable = false
        gravity = Gravity.CENTER
        setTextAppearance(R.style.Body)
        setTextColor(0xFFFFFFFF.toInt())
        background = null
        minWidth = px(52)
        minimumWidth = px(52)
        setPadding(px(8), 0, px(8), 0)
        row.addView(this, LinearLayout.LayoutParams(-2, px(48)))
    }

    private fun key(row: LinearLayout, label: String, code: Int) {
        button(row, label).setOnClickListener {
            send(KeyEvent.ACTION_DOWN, code, meta)
            send(KeyEvent.ACTION_UP, code, meta)
        }
    }

    private fun sticky(row: LinearLayout, label: String, code: Int, adds: Int) {
        val button = button(row, label)
        button.setOnClickListener {
            if (held.remove(code) == null) {
                held[code] = adds
                send(KeyEvent.ACTION_DOWN, code, meta)
                button.setBackgroundColor(0x66FFFFFF)
            } else {
                send(KeyEvent.ACTION_UP, code, meta)
                button.background = null
            }
        }
    }

    /** Nothing stays held once the row is gone. */
    fun release() {
        for (code in held.keys.toList()) send(KeyEvent.ACTION_UP, code, 0)
        held.clear()
    }
}
