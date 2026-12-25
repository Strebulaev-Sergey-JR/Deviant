package app.gamedeck.play

import android.annotation.SuppressLint
import android.content.Context
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Paint
import android.view.HapticFeedbackConstants
import android.view.KeyEvent
import android.view.MotionEvent
import android.view.View
import app.gamedeck.R
import app.gamedeck.themed
import kotlin.math.hypot
import kotlin.math.roundToInt

/**
 * The controller drawn over the game. Every control is a view of its own, so Android shares the
 * fingers out between them and whatever a finger misses goes to the game underneath.
 *
 * It acts either as an Xbox pad or, for games that only know a keyboard, as keys.
 */
@SuppressLint("ViewConstructor")
class ScreenPad(
    context: Context,
    private val asKeys: Boolean,
    private val pad: (PadState) -> Unit,
    private val key: (action: Int, keyCode: Int) -> Unit,
) : Board(context) {
    private val state = PadState()
    private val heldKeys = HashSet<Int>()
    private val unit = resources.displayMetrics.density

    private class Spot(val view: View, val x: Float, val y: Float, val width: Float, val height: Float)

    private val spots = ArrayList<Spot>()

    init {
        // Positions are from the nearest corner, in dp; negative means from the right or bottom edge.
        add(Stick(left = true), 30f, -168f, 132f, 132f)
        add(Stick(left = false), -250f, -128f, 112f, 112f)
        add(Cross(), 172f, -112f, 104f, 104f)
        face(if (asKeys) "␣" else "A", PadState.A, -92f, -70f)
        face(if (asKeys) "Esc" else "B", PadState.B, -54f, -116f)
        face(if (asKeys) "E" else "X", PadState.X, -130f, -116f)
        face(if (asKeys) "R" else "Y", PadState.Y, -92f, -162f)
        add(Button(if (asKeys) "Shift" else "LB") { press(PadState.LB, it) }, 24f, 62f, 68f, 36f)
        add(Button(if (asKeys) "Q" else "LT") { trigger(left = true, it) }, 24f, 18f, 68f, 36f)
        add(Button(if (asKeys) "F" else "RB") { press(PadState.RB, it) }, -92f, 62f, 68f, 36f)
        add(Button(if (asKeys) "Ctrl" else "RT") { trigger(left = false, it) }, -92f, 18f, 68f, 36f)
        add(Button(if (asKeys) "Tab" else "⧉") { press(PadState.BACK, it) }, 108f, 18f, 46f, 30f)
        add(Button(if (asKeys) "Enter" else "☰") { press(PadState.START, it) }, -154f, 18f, 46f, 30f)
        if (!asKeys) {
            add(Button("L3") { press(PadState.L3, it) }, 172f, -156f, 40f, 34f)
            add(Button("R3") { press(PadState.R3, it) }, -296f, -52f, 40f, 34f)
        }
    }

    private fun add(view: View, x: Float, y: Float, width: Float, height: Float) {
        spots += Spot(view, x, y, width, height)
    }

    private fun face(label: String, bit: Int, x: Float, y: Float) =
        add(Button(label) { press(bit, it) }, x, y, 46f, 46f)

    override fun onMeasure(widthMeasureSpec: Int, heightMeasureSpec: Int) {
        val width = MeasureSpec.getSize(widthMeasureSpec)
        val height = MeasureSpec.getSize(heightMeasureSpec)
        // Small screens get a smaller pad, so it never covers itself.
        val scale = unit * minOf(1f, width / unit / 640f, height / unit / 340f)
        for (spot in spots) {
            val left = ((if (spot.x < 0) width / scale + spot.x else spot.x) * scale).roundToInt()
            val top = ((if (spot.y < 0) height / scale + spot.y else spot.y) * scale).roundToInt()
            val right = left + (spot.width * scale).roundToInt()
            val bottom = top + (spot.height * scale).roundToInt()
            place(spot.view, left, top, right, bottom)
        }
        super.onMeasure(widthMeasureSpec, heightMeasureSpec)
    }

    /** Lets go of everything, for when the pad is taken off the screen. */
    fun release() {
        state.buttons = 0
        state.lx = 0
        state.ly = 0
        state.rx = 0
        state.ry = 0
        state.lt = 0
        state.rt = 0
        changed()
    }

    private fun press(bit: Int, down: Boolean) {
        state.buttons = if (down) state.buttons or bit else state.buttons and bit.inv()
        changed()
    }

    private fun trigger(left: Boolean, down: Boolean) {
        val value = if (down) PadState.FULL else 0
        if (left) state.lt = value else state.rt = value
        changed()
    }

    private fun changed() {
        if (!asKeys) {
            pad(state)
            return
        }
        val wanted = HashSet<Int>()
        for ((bit, code) in BUTTON_KEYS) if (state.buttons and bit != 0) wanted += code
        if (state.lt > 0) wanted += KeyEvent.KEYCODE_Q
        if (state.rt > 0) wanted += KeyEvent.KEYCODE_CTRL_LEFT
        direction(state.lx, state.ly, wanted, KeyEvent.KEYCODE_W, KeyEvent.KEYCODE_A, KeyEvent.KEYCODE_S, KeyEvent.KEYCODE_D)
        direction(
            state.rx, state.ry, wanted,
            KeyEvent.KEYCODE_DPAD_UP, KeyEvent.KEYCODE_DPAD_LEFT, KeyEvent.KEYCODE_DPAD_DOWN, KeyEvent.KEYCODE_DPAD_RIGHT,
        )
        for (code in heldKeys - wanted) key(KeyEvent.ACTION_UP, code)
        for (code in wanted - heldKeys) key(KeyEvent.ACTION_DOWN, code)
        heldKeys.clear()
        heldKeys += wanted
    }

    private fun direction(x: Int, y: Int, into: MutableSet<Int>, up: Int, left: Int, down: Int, right: Int) {
        val edge = PadState.FULL * 2 / 5
        if (y > edge) into += up
        if (y < -edge) into += down
        if (x < -edge) into += left
        if (x > edge) into += right
    }

    private val lit = context.themed(R.attr.accent) and 0x00FFFFFF or (0x99 shl 24)
    private val paint = Paint(Paint.ANTI_ALIAS_FLAG).apply { textAlign = Paint.Align.CENTER }

    private fun disc(canvas: Canvas, x: Float, y: Float, radius: Float, active: Boolean) {
        paint.style = Paint.Style.FILL
        paint.color = if (active) lit else 0x59101820
        canvas.drawCircle(x, y, radius, paint)
        paint.style = Paint.Style.STROKE
        paint.strokeWidth = 1.5f * unit
        paint.color = 0x80FFFFFF.toInt()
        canvas.drawCircle(x, y, radius - unit, paint)
    }

    private fun label(canvas: Canvas, text: String, x: Float, y: Float, size: Float) {
        paint.style = Paint.Style.FILL
        paint.color = Color.WHITE
        paint.alpha = 210
        paint.textSize = size
        canvas.drawText(text, x, y - (paint.ascent() + paint.descent()) / 2, paint)
    }

    @SuppressLint("ViewConstructor", "ClickableViewAccessibility")
    private inner class Button(private val text: String, private val act: (Boolean) -> Unit) : View(context) {
        private var down = false

        override fun onTouchEvent(event: MotionEvent): Boolean {
            when (event.actionMasked) {
                MotionEvent.ACTION_DOWN -> set(true)
                MotionEvent.ACTION_UP, MotionEvent.ACTION_CANCEL -> set(false)
            }
            return true
        }

        private fun set(now: Boolean) {
            down = now
            // The game first: the way to the vibrator leads through another process.
            act(now)
            if (now) performHapticFeedback(HapticFeedbackConstants.VIRTUAL_KEY)
            invalidate()
        }

        override fun onDraw(canvas: Canvas) {
            if (width > height) {
                paint.style = Paint.Style.FILL
                paint.color = if (down) lit else 0x59101820
                canvas.drawRoundRect(0f, 0f, width.toFloat(), height.toFloat(), height / 2f, height / 2f, paint)
            } else {
                disc(canvas, width / 2f, height / 2f, width / 2f, down)
            }
            label(canvas, text, width / 2f, height / 2f, height * if (text.length > 2) 0.34f else 0.44f)
        }
    }

    @SuppressLint("ClickableViewAccessibility")
    private inner class Stick(private val left: Boolean) : View(context) {
        private var x = 0f
        private var y = 0f
        private var held = false

        override fun onTouchEvent(event: MotionEvent): Boolean {
            held = event.actionMasked != MotionEvent.ACTION_UP && event.actionMasked != MotionEvent.ACTION_CANCEL
            val reach = width * 0.33f
            x = if (held) (event.x - width / 2f) / reach else 0f
            y = if (held) (event.y - height / 2f) / reach else 0f
            val length = hypot(x, y)
            if (length > 1f) {
                x /= length
                y /= length
            }
            if (left) {
                state.lx = PadState.stick(x)
                state.ly = PadState.stick(-y)
            } else {
                state.rx = PadState.stick(x)
                state.ry = PadState.stick(-y)
            }
            changed()
            invalidate()
            return true
        }

        override fun onDraw(canvas: Canvas) {
            val middle = width / 2f
            disc(canvas, middle, middle, middle, false)
            disc(canvas, middle + x * width * 0.33f, middle + y * width * 0.33f, width * 0.2f, held)
        }
    }

    /** The directional pad, with diagonals. */
    @SuppressLint("ClickableViewAccessibility")
    private inner class Cross : View(context) {
        private var bits = 0

        override fun onTouchEvent(event: MotionEvent): Boolean {
            var now = 0
            if (event.actionMasked != MotionEvent.ACTION_UP && event.actionMasked != MotionEvent.ACTION_CANCEL) {
                val x = event.x / width - 0.5f
                val y = event.y / height - 0.5f
                if (x < -0.17f) now = now or PadState.LEFT
                if (x > 0.17f) now = now or PadState.RIGHT
                if (y < -0.17f) now = now or PadState.UP
                if (y > 0.17f) now = now or PadState.DOWN
            }
            if (now != bits) {
                bits = now
                state.buttons = state.buttons and ALL.inv() or now
                changed()
                if (now != 0) performHapticFeedback(HapticFeedbackConstants.VIRTUAL_KEY)
                invalidate()
            }
            return true
        }

        override fun onDraw(canvas: Canvas) {
            val third = width / 3f
            disc(canvas, width / 2f, height / 2f, width / 2f, false)
            val arrows = listOf(
                Triple("▲", PadState.UP, 1.5f to 0.55f),
                Triple("▼", PadState.DOWN, 1.5f to 2.45f),
                Triple("◀", PadState.LEFT, 0.55f to 1.5f),
                Triple("▶", PadState.RIGHT, 2.45f to 1.5f),
            )
            for ((text, bit, at) in arrows) {
                if (bits and bit != 0) disc(canvas, at.first * third, at.second * third, third / 2, true)
                label(canvas, text, at.first * third, at.second * third, third * 0.5f)
            }
        }
    }

    private companion object {
        const val ALL = PadState.UP or PadState.DOWN or PadState.LEFT or PadState.RIGHT
        val BUTTON_KEYS = listOf(
            PadState.A to KeyEvent.KEYCODE_SPACE,
            PadState.B to KeyEvent.KEYCODE_ESCAPE,
            PadState.X to KeyEvent.KEYCODE_E,
            PadState.Y to KeyEvent.KEYCODE_R,
            PadState.LB to KeyEvent.KEYCODE_SHIFT_LEFT,
            PadState.RB to KeyEvent.KEYCODE_F,
            PadState.BACK to KeyEvent.KEYCODE_TAB,
            PadState.START to KeyEvent.KEYCODE_ENTER,
            PadState.UP to KeyEvent.KEYCODE_DPAD_UP,
            PadState.DOWN to KeyEvent.KEYCODE_DPAD_DOWN,
            PadState.LEFT to KeyEvent.KEYCODE_DPAD_LEFT,
            PadState.RIGHT to KeyEvent.KEYCODE_DPAD_RIGHT,
        )
    }
}
