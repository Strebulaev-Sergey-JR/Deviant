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
import android.view.InputDevice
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
 * right button or drag to scroll, and holding then moving drags.
 */
@SuppressLint("ViewConstructor")
class Pointer(context: Context, private val desktop: Desktop) : View(context) {
    var trackpad = false
        set(value) {
            field = value
            invalidate()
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
            invalidate()
        }

    var softKeyboard = false

    // Where the desktop is on this view, set by the owner when it scales the picture.
    private var offsetX = 0f
    private var offsetY = 0f
    private var scaleX_ = 1f
    private var scaleY_ = 1f

    private var cursorX = desktop.width / 2f
    private var cursorY = desktop.height / 2f
    private val slop = ViewConfiguration.get(context).scaledTouchSlop
    private var downX = 0f
    private var downY = 0f
    private var lastX = 0f
    private var lastY = 0f
    private var downTime = 0L
    private var moved = false
    private var fingers = 0
    private var dragging = false
    private var scrolled = 0f
    private var remainderX = 0f
    private var remainderY = 0f

    private val arrow = Path().apply {
        moveTo(0f, 0f)
        lineTo(0f, 17f)
        lineTo(4.5f, 13f)
        lineTo(8f, 20f)
        lineTo(11f, 18.5f)
        lineTo(7.5f, 12f)
        lineTo(13f, 12f)
        close()
    }
    private val paint = Paint(Paint.ANTI_ALIAS_FLAG)

    init {
        isFocusable = true
        isFocusableInTouchMode = true
    }

    fun setMapping(offsetX: Float, offsetY: Float, scaleX: Float, scaleY: Float) {
        this.offsetX = offsetX
        this.offsetY = offsetY
        scaleX_ = scaleX
        scaleY_ = scaleY
        cursorX = cursorX.coerceIn(0f, desktop.width - 1f)
        cursorY = cursorY.coerceIn(0f, desktop.height - 1f)
        invalidate()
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

    private fun desktopX(x: Float) = ((x - offsetX) / scaleX_).roundToInt().coerceIn(0, desktop.width - 1)

    private fun desktopY(y: Float) = ((y - offsetY) / scaleY_).roundToInt().coerceIn(0, desktop.height - 1)

    private fun send(action: Int, x: Int, y: Int, buttons: Int, scroll: Int = 0) {
        if (desktop.handle != 0) WineDriver.wine_motion_event(desktop.handle, action, x, y, buttons, scroll)
    }

    private fun sendRelative(action: Int, dx: Float, dy: Float, buttons: Int, scroll: Int = 0) {
        remainderX += dx
        remainderY += dy
        val x = remainderX.toInt()
        val y = remainderY.toInt()
        remainderX -= x
        remainderY -= y
        if (desktop.handle != 0) WineDriver.wine_relative_motion_event(desktop.handle, action, x, y, buttons, scroll)
    }

    private fun click(button: Int) {
        val x = cursorX.toInt()
        val y = cursorY.toInt()
        send(MotionEvent.ACTION_DOWN, x, y, button)
        postDelayed({ send(MotionEvent.ACTION_UP, x, y, 0) }, CLICK_MS)
    }

    @SuppressLint("ClickableViewAccessibility")
    override fun onTouchEvent(event: MotionEvent): Boolean {
        if (event.isFromSource(InputDevice.SOURCE_MOUSE)) return mouse(event)
        if (trackpad) return trackpadTouch(event)
        val x = desktopX(event.x)
        val y = desktopY(event.y)
        when (event.actionMasked) {
            MotionEvent.ACTION_DOWN -> {
                dragging = true
                send(MotionEvent.ACTION_DOWN, x, y, MotionEvent.BUTTON_PRIMARY)
            }
            MotionEvent.ACTION_POINTER_DOWN -> {
                // The second finger turns the press into a right click where the first one is.
                if (dragging) {
                    dragging = false
                    send(MotionEvent.ACTION_UP, x, y, 0)
                    send(MotionEvent.ACTION_DOWN, x, y, MotionEvent.BUTTON_SECONDARY)
                    send(MotionEvent.ACTION_UP, x, y, 0)
                }
            }
            MotionEvent.ACTION_MOVE -> if (dragging) send(MotionEvent.ACTION_MOVE, x, y, MotionEvent.BUTTON_PRIMARY)
            MotionEvent.ACTION_UP, MotionEvent.ACTION_CANCEL -> {
                if (dragging) send(MotionEvent.ACTION_UP, x, y, 0)
                dragging = false
            }
        }
        return true
    }

    private fun trackpadTouch(event: MotionEvent): Boolean {
        var centreX = 0f
        var centreY = 0f
        for (i in 0 until event.pointerCount) {
            centreX += event.getX(i)
            centreY += event.getY(i)
        }
        centreX /= event.pointerCount
        centreY /= event.pointerCount

        when (event.actionMasked) {
            MotionEvent.ACTION_DOWN -> {
                downX = event.x
                downY = event.y
                downTime = SystemClock.uptimeMillis()
                moved = false
                fingers = 1
                scrolled = 0f
                postDelayed(hold, ViewConfiguration.getLongPressTimeout().toLong())
            }
            MotionEvent.ACTION_POINTER_DOWN -> {
                fingers = maxOf(fingers, event.pointerCount)
                removeCallbacks(hold)
            }
            MotionEvent.ACTION_MOVE -> {
                if (!moved && (abs(event.x - downX) > slop || abs(event.y - downY) > slop)) {
                    moved = true
                    if (!dragging) removeCallbacks(hold)
                }
                if (moved) move(centreX - lastX, centreY - lastY, event.pointerCount)
            }
            MotionEvent.ACTION_UP, MotionEvent.ACTION_CANCEL -> {
                removeCallbacks(hold)
                if (dragging) {
                    dragging = false
                    send(MotionEvent.ACTION_UP, cursorX.toInt(), cursorY.toInt(), 0)
                } else if (!moved && event.actionMasked == MotionEvent.ACTION_UP &&
                    SystemClock.uptimeMillis() - downTime < TAP_MS
                ) {
                    click(if (fingers > 1) MotionEvent.BUTTON_SECONDARY else MotionEvent.BUTTON_PRIMARY)
                }
            }
        }
        // The centre jumps when a finger lands or lifts, so it is measured again without that finger.
        if (event.actionMasked == MotionEvent.ACTION_POINTER_UP) {
            val gone = event.actionIndex
            centreX = (centreX * event.pointerCount - event.getX(gone)) / (event.pointerCount - 1)
            centreY = (centreY * event.pointerCount - event.getY(gone)) / (event.pointerCount - 1)
        }
        lastX = centreX
        lastY = centreY
        return true
    }

    private val hold = Runnable {
        dragging = true
        performHapticFeedback(android.view.HapticFeedbackConstants.LONG_PRESS)
        send(MotionEvent.ACTION_DOWN, cursorX.toInt(), cursorY.toInt(), MotionEvent.BUTTON_PRIMARY)
    }

    private fun move(dx: Float, dy: Float, count: Int) {
        if (count > 1) {
            scrolled += dy
            val steps = (scrolled / SCROLL_STEP).toInt()
            if (steps != 0) {
                scrolled -= steps * SCROLL_STEP
                send(MotionEvent.ACTION_SCROLL, cursorX.toInt(), cursorY.toInt(), 0, steps)
            }
            return
        }
        val buttons = if (dragging) MotionEvent.BUTTON_PRIMARY else 0
        if (captured) {
            sendRelative(MotionEvent.ACTION_MOVE, dx / scaleX_ * SPEED, dy / scaleY_ * SPEED, buttons)
            return
        }
        cursorX = (cursorX + dx / scaleX_ * SPEED).coerceIn(0f, desktop.width - 1f)
        cursorY = (cursorY + dy / scaleY_ * SPEED).coerceIn(0f, desktop.height - 1f)
        send(MotionEvent.ACTION_MOVE, cursorX.toInt(), cursorY.toInt(), buttons)
        invalidate()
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
        cursorX = desktopX(event.x).toFloat()
        cursorY = desktopY(event.y).toFloat()
        send(event.action, cursorX.toInt(), cursorY.toInt(), event.buttonState, event.getAxisValue(MotionEvent.AXIS_VSCROLL).toInt())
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
        sendRelative(event.action, event.x, event.y, event.buttonState, event.getAxisValue(MotionEvent.AXIS_VSCROLL).toInt())
        return true
    }

    override fun onDraw(canvas: Canvas) {
        if (!trackpad || captured) return
        val size = resources.displayMetrics.density
        canvas.save()
        canvas.translate(offsetX + cursorX * scaleX_, offsetY + cursorY * scaleY_)
        canvas.scale(size, size)
        paint.style = Paint.Style.FILL
        paint.color = Color.WHITE
        canvas.drawPath(arrow, paint)
        paint.style = Paint.Style.STROKE
        paint.strokeWidth = 1f
        paint.color = Color.BLACK
        canvas.drawPath(arrow, paint)
        canvas.restore()
    }

    override fun onCheckIsTextEditor() = softKeyboard

    /** The driver takes keys, not text, so typed text goes out as the key presses that type it. */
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
        }
    }

    private companion object {
        const val CLICK_MS = 60L
        const val TAP_MS = 250L
        const val SCROLL_STEP = 40f
        const val SPEED = 1.3f
    }
}
