package app.gamedeck.play

import android.annotation.SuppressLint
import android.content.Context
import android.graphics.Bitmap
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Paint
import android.graphics.Path
import android.os.SystemClock
import android.text.InputType
import android.view.HapticFeedbackConstants
import android.view.InputDevice
import android.view.KeyCharacterMap
import android.view.KeyEvent
import android.view.MotionEvent
import android.view.PointerIcon
import android.view.View
import android.view.ViewConfiguration
import android.view.inputmethod.BaseInputConnection
import android.view.inputmethod.EditorInfo
import android.view.inputmethod.InputConnection
import app.amphora.sdk.internal.driver.WineDriver
import kotlin.math.abs
import kotlin.math.roundToInt

/**
 * The layer over the game that turns fingers and mice into a Windows pointer.
 *
 * Touch works in one of two ways. Directly: the pointer goes where the finger is, a second finger is
 * the right button. As a trackpad: the finger moves the pointer, a tap clicks, two fingers tap for the
 * right button or drag to scroll, and holding then moving drags. While the game has taken over the
 * mouse only movements mean anything to it, so then every finger works as on a trackpad.
 *
 * The on-screen controller sees every finger first and passes on those that are not on a button.
 */
@SuppressLint("ViewConstructor", "ClickableViewAccessibility")
class Pointer(context: Context, private val desktop: Desktop) : Board(context) {
    var trackpad = false
        set(value) {
            field = value
            showArrow()
        }

    /** Set by the game when it takes over the mouse, as shooters do: only movements matter then. */
    var captured = false
        set(value) {
            field = value
            if (value) {
                requestFocus()
                requestPointerCapture()
            } else {
                releasePointerCapture()
            }
            showArrow()
        }

    /** A stick on the screen moves the pointer, so the player has to see it. */
    var arrowWanted = false
        set(value) {
            field = value
            showArrow()
        }

    /** The player's wish, 1 for the usual speed. */
    var speed = 1f

    var softKeyboard = false

    /** How far down this view the pointer is: where the player last pointed at. */
    val cursorAt get() = offsetY + cursorY * scaleY_

    // Where the desktop is on this view, set by the owner when it scales the picture.
    private var offsetX = 0f
    private var offsetY = 0f
    private var scaleX_ = 1f
    private var scaleY_ = 1f

    private var cursorX = desktop.width / 2f
    private var cursorY = desktop.height / 2f
    private var remainderX = 0f
    private var remainderY = 0f

    /** The buttons held by touch, and those held on the on-screen controller. */
    private var touched = 0
    private var held = 0

    private val arrow = Arrow(context)

    init {
        isFocusable = true
        isFocusableInTouchMode = true
        val unit = resources.displayMetrics.density
        place(arrow, 0, 0, (15 * unit).roundToInt(), (22 * unit).roundToInt())
        showArrow()
    }

    /** Moved as a whole, so a moving pointer has nothing painted again. */
    private class Arrow(context: Context) : View(context) {
        private val shape = Path().apply {
            moveTo(0f, 0f)
            lineTo(0f, 17f)
            lineTo(4.5f, 13f)
            lineTo(8f, 20f)
            lineTo(11f, 18.5f)
            lineTo(7.5f, 12f)
            lineTo(13f, 12f)
            close()
        }
        private val inside = Paint(Paint.ANTI_ALIAS_FLAG).apply { color = Color.WHITE }
        private val edge = Paint(Paint.ANTI_ALIAS_FLAG).apply {
            style = Paint.Style.STROKE
            strokeWidth = 1f
            color = Color.BLACK
        }

        override fun onDraw(canvas: Canvas) {
            val size = resources.displayMetrics.density
            canvas.scale(size, size)
            canvas.translate(0.5f, 0.5f)
            canvas.drawPath(shape, inside)
            canvas.drawPath(shape, edge)
        }
    }

    private fun showArrow() {
        arrow.visibility = if ((trackpad || arrowWanted) && !captured) VISIBLE else GONE
        placeArrow()
    }

    private fun placeArrow() {
        if (arrow.visibility != VISIBLE) return
        arrow.translationX = offsetX + cursorX * scaleX_
        arrow.translationY = offsetY + cursorY * scaleY_
    }

    fun setMapping(offsetX: Float, offsetY: Float, scaleX: Float, scaleY: Float) {
        this.offsetX = offsetX
        this.offsetY = offsetY
        scaleX_ = scaleX
        scaleY_ = scaleY
        goTo(cursorX, cursorY)
    }

    fun setCursor(id: Int, width: Int, height: Int, hotspotX: Int, hotspotY: Int, pixels: IntArray?) {
        pointerIcon = if (pixels != null && width > 0 && height > 0 && pixels.size >= width * height) {
            PointerIcon.create(
                Bitmap.createBitmap(pixels, width, height, Bitmap.Config.ARGB_8888),
                hotspotX.coerceIn(0, width - 1).toFloat(),
                hotspotY.coerceIn(0, height - 1).toFloat(),
            )
        } else {
            PointerIcon.getSystemIcon(context, id)
        }
    }

    private fun goTo(x: Float, y: Float) {
        cursorX = x.coerceIn(0f, desktop.width - 1f)
        cursorY = y.coerceIn(0f, desktop.height - 1f)
        placeArrow()
    }

    /** To the place on the desktop that is under a place on this view. */
    private fun goUnder(x: Float, y: Float) =
        goTo(((x - offsetX) / scaleX_).roundToInt().toFloat(), ((y - offsetY) / scaleY_).roundToInt().toFloat())

    /** Tells the game what the mouse does now: where it is, or only how far it went once the game has taken it over. */
    private fun tell(action: Int, buttons: Int = touched or held, scroll: Int = 0) {
        if (desktop.handle == 0) return
        if (captured) WineDriver.wine_relative_motion_event(desktop.handle, action, 0, 0, buttons, scroll)
        else WineDriver.wine_motion_event(desktop.handle, action, cursorX.toInt(), cursorY.toInt(), buttons, scroll)
    }

    private fun tellMoved(action: Int, dx: Float, dy: Float, buttons: Int, scroll: Int = 0) {
        remainderX += dx
        remainderY += dy
        val x = remainderX.toInt()
        val y = remainderY.toInt()
        remainderX -= x
        remainderY -= y
        if (desktop.handle != 0) WineDriver.wine_relative_motion_event(desktop.handle, action, x, y, buttons, scroll)
    }

    /** Moves the pointer by so many points of the desktop, as a mouse does. */
    fun push(dx: Float, dy: Float) {
        val x = dx * speed
        val y = dy * speed
        if (captured) {
            tellMoved(MotionEvent.ACTION_MOVE, x, y, touched or held)
        } else {
            goTo(cursorX + x, cursorY + y)
            tell(MotionEvent.ACTION_MOVE)
        }
    }

    /** A mouse button on the on-screen controller. */
    fun hold(button: Int, down: Boolean) {
        held = if (down) held or button else held and button.inv()
        if (touched and button == 0) tell(if (down) MotionEvent.ACTION_BUTTON_PRESS else MotionEvent.ACTION_BUTTON_RELEASE)
    }

    fun wheel(step: Int) = tell(MotionEvent.ACTION_SCROLL, scroll = step)

    private fun press(button: Int) {
        touched = touched or button
        if (held and button == 0) tell(MotionEvent.ACTION_DOWN)
    }

    private fun lift() {
        val gone = touched and held.inv()
        touched = 0
        if (gone != 0) tell(MotionEvent.ACTION_UP)
    }

    private val liftLater = Runnable(::lift)

    private fun click(button: Int) {
        removeCallbacks(liftLater)
        lift()
        press(button)
        postDelayed(liftLater, CLICK_MS)
    }

    // Fingers. Each has a place of its own here for as long as it is on the screen.

    private val slop = ViewConfiguration.get(context).scaledTouchSlop
    private val ids = IntArray(FINGERS) { -1 }
    private val xs = FloatArray(FINGERS)
    private val ys = FloatArray(FINGERS)
    private var count = 0

    /** Decided by the first finger for all that join it. */
    private var asTrackpad = false
    private var main = -1
    private var most = 0
    private var downX = 0f
    private var downY = 0f
    private var downTime = 0L
    private var lastX = 0f
    private var lastY = 0f
    private var moved = false
    private var dragging = false
    private var scrolled = 0f

    private fun slot(id: Int): Int {
        for (i in 0 until FINGERS) if (ids[i] == id) return i
        return -1
    }

    fun fingerDown(id: Int, x: Float, y: Float) {
        val slot = slot(-1)
        if (slot < 0) return
        ids[slot] = id
        xs[slot] = x
        ys[slot] = y
        count++
        if (count == 1) {
            asTrackpad = trackpad || captured
            main = slot
            most = 1
            moved = false
            dragging = false
            scrolled = 0f
            downX = x
            downY = y
            downTime = SystemClock.uptimeMillis()
            if (asTrackpad) {
                postDelayed(longPress, ViewConfiguration.getLongPressTimeout().toLong())
            } else {
                dragging = true
                goUnder(x, y)
                press(MotionEvent.BUTTON_PRIMARY)
            }
        } else {
            most = maxOf(most, count)
            removeCallbacks(longPress)
            // The second finger turns the press into a right click where the first one is.
            if (!asTrackpad && dragging) {
                dragging = false
                lift()
                press(MotionEvent.BUTTON_SECONDARY)
                lift()
            }
        }
        measure()
    }

    /** Only notes where the finger is: all of them move at once, see [fingersMoved]. */
    fun fingerMoved(id: Int, x: Float, y: Float) {
        val slot = slot(id)
        if (slot < 0 || (xs[slot] == x && ys[slot] == y)) return
        xs[slot] = x
        ys[slot] = y
        stirred = true
    }

    private var stirred = false

    fun fingersMoved() {
        if (!stirred || count == 0) return
        stirred = false
        if (!asTrackpad) {
            if (!dragging) return
            goUnder(xs[main], ys[main])
            tell(MotionEvent.ACTION_MOVE)
            return
        }
        val beforeX = lastX
        val beforeY = lastY
        measure()
        if (!moved && ids[main] >= 0 && (abs(xs[main] - downX) > slop || abs(ys[main] - downY) > slop)) {
            moved = true
            if (!dragging) removeCallbacks(longPress)
        }
        if (moved) drag(lastX - beforeX, lastY - beforeY)
    }

    fun fingerUp(id: Int) {
        val slot = slot(id)
        if (slot < 0) return
        ids[slot] = -1
        count--
        if (slot == main && !asTrackpad && dragging) {
            dragging = false
            lift()
        }
        if (count > 0) {
            // The middle between the fingers jumps when one of them is gone.
            measure()
            return
        }
        removeCallbacks(longPress)
        if (!asTrackpad) return
        if (dragging) {
            dragging = false
            lift()
        } else if (!moved && SystemClock.uptimeMillis() - downTime < TAP_MS) {
            click(if (most > 1) MotionEvent.BUTTON_SECONDARY else MotionEvent.BUTTON_PRIMARY)
        }
    }

    fun fingersCancelled() {
        if (count == 0) return
        ids.fill(-1)
        count = 0
        removeCallbacks(longPress)
        if (dragging) lift()
        dragging = false
    }

    /** The middle between the fingers. */
    private fun measure() {
        var x = 0f
        var y = 0f
        for (i in 0 until FINGERS) {
            if (ids[i] < 0) continue
            x += xs[i]
            y += ys[i]
        }
        lastX = x / count
        lastY = y / count
    }

    private val longPress = Runnable {
        dragging = true
        performHapticFeedback(HapticFeedbackConstants.LONG_PRESS)
        press(MotionEvent.BUTTON_PRIMARY)
    }

    private fun drag(dx: Float, dy: Float) {
        if (count > 1) {
            scrolled += dy
            val steps = (scrolled / SCROLL_STEP).toInt()
            if (steps != 0) {
                scrolled -= steps * SCROLL_STEP
                wheel(steps)
            }
            return
        }
        push(dx / scaleX_ * SPEED, dy / scaleY_ * SPEED)
    }

    /** Fingers come here themselves only while no controller is drawn. */
    override fun onTouchEvent(event: MotionEvent): Boolean {
        if (event.isFromSource(InputDevice.SOURCE_MOUSE)) return mouse(event)
        val index = event.actionIndex
        when (event.actionMasked) {
            MotionEvent.ACTION_DOWN, MotionEvent.ACTION_POINTER_DOWN ->
                fingerDown(event.getPointerId(index), event.getX(index), event.getY(index))
            MotionEvent.ACTION_MOVE -> {
                for (i in 0 until event.pointerCount) fingerMoved(event.getPointerId(i), event.getX(i), event.getY(i))
                fingersMoved()
            }
            MotionEvent.ACTION_UP, MotionEvent.ACTION_POINTER_UP -> fingerUp(event.getPointerId(index))
            MotionEvent.ACTION_CANCEL -> fingersCancelled()
        }
        return true
    }

    /** A real mouse, or a laptop trackpad. */
    private fun mouse(event: MotionEvent): Boolean {
        // The primary button also arrives as a touch, which already carries it.
        val action = event.actionMasked
        if ((action == MotionEvent.ACTION_BUTTON_PRESS || action == MotionEvent.ACTION_BUTTON_RELEASE) &&
            event.actionButton == MotionEvent.BUTTON_PRIMARY
        ) {
            return true
        }
        goUnder(event.x, event.y)
        if (desktop.handle != 0) {
            WineDriver.wine_motion_event(
                desktop.handle, event.action, cursorX.toInt(), cursorY.toInt(), event.buttonState or held,
                event.getAxisValue(MotionEvent.AXIS_VSCROLL).toInt(),
            )
        }
        return true
    }

    override fun onGenericMotionEvent(event: MotionEvent): Boolean =
        if (event.isFromSource(InputDevice.SOURCE_CLASS_POINTER)) mouse(event) else super.onGenericMotionEvent(event)

    override fun onCapturedPointerEvent(event: MotionEvent): Boolean {
        val action = event.actionMasked
        if ((action == MotionEvent.ACTION_BUTTON_PRESS || action == MotionEvent.ACTION_BUTTON_RELEASE) &&
            event.actionButton == MotionEvent.BUTTON_PRIMARY
        ) {
            return true
        }
        tellMoved(
            event.action, event.x * speed, event.y * speed, event.buttonState or held,
            event.getAxisValue(MotionEvent.AXIS_VSCROLL).toInt(),
        )
        return true
    }

    override fun onCheckIsTextEditor() = softKeyboard

    /**
     * The driver takes keys, not text, so typed text goes out as the key presses that type it, and
     * what no key types as the character itself.
     */
    override fun onCreateInputConnection(outAttrs: EditorInfo): InputConnection? {
        if (!softKeyboard) return null
        outAttrs.inputType = InputType.TYPE_CLASS_TEXT or InputType.TYPE_TEXT_VARIATION_VISIBLE_PASSWORD
        outAttrs.imeOptions = EditorInfo.IME_FLAG_NO_FULLSCREEN or EditorInfo.IME_FLAG_NO_EXTRACT_UI
        return object : BaseInputConnection(this, false) {
            override fun deleteSurroundingText(beforeLength: Int, afterLength: Int): Boolean {
                repeat(beforeLength) {
                    sendKeyEvent(KeyEvent(KeyEvent.ACTION_DOWN, KeyEvent.KEYCODE_DEL))
                    sendKeyEvent(KeyEvent(KeyEvent.ACTION_UP, KeyEvent.KEYCODE_DEL))
                }
                return true
            }

            override fun sendKeyEvent(event: KeyEvent): Boolean {
                if (event.keyCode == KeyEvent.KEYCODE_BACK || desktop.handle == 0) return super.sendKeyEvent(event)
                // Words, and letters that the phone's keys do not have, come as characters in one event.
                @Suppress("DEPRECATION")
                val words = event.characters
                    .takeIf { event.action == KeyEvent.ACTION_MULTIPLE && event.keyCode == KeyEvent.KEYCODE_UNKNOWN }
                if (words == null) key(event) else words.forEach(::type)
                return true
            }
        }
    }

    private val keys by lazy { KeyCharacterMap.load(KeyCharacterMap.VIRTUAL_KEYBOARD) }

    /** Straight to the game, so that keys and characters arrive in the order they were typed in. */
    private fun key(event: KeyEvent) {
        WineDriver.wine_keyboard_event(desktop.handle, event.action, event.keyCode, event.metaState)
    }

    private fun type(char: Char) {
        val presses = keys.getEvents(charArrayOf(char))
        if (presses != null) {
            presses.forEach(::key)
            return
        }
        // The runtime's driver takes a code above all keys as a character: native/wine/typed-characters.patch.
        for (action in intArrayOf(KeyEvent.ACTION_DOWN, KeyEvent.ACTION_UP)) {
            WineDriver.wine_keyboard_event(desktop.handle, action, CHARACTER + char.code, 0)
        }
    }

    private companion object {
        const val CHARACTER = 0x10000
        const val FINGERS = 10
        const val CLICK_MS = 60L
        const val TAP_MS = 250L
        const val SCROLL_STEP = 40f
        const val SPEED = 1.3f
    }
}
