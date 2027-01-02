package app.gamedeck.play

import android.annotation.SuppressLint
import android.content.Context
import android.view.MotionEvent
import android.view.View
import android.view.ViewConfiguration
import kotlin.math.hypot

/**
 * The button into the game's menu can be carried off what it covers: it stays where it is put, in
 * every game, and dims while it is left alone.
 */
object Carried {
    private const val RESTING = 0.45f
    private const val AWAKE = 3000L

    @SuppressLint("ClickableViewAccessibility")
    fun place(button: View) {
        val prefs = button.context.getSharedPreferences("menu_button", Context.MODE_PRIVATE)
        val slop = ViewConfiguration.get(button.context).scaledTouchSlop
        val dim = Runnable { button.animate().alpha(RESTING).setDuration(400) }
        fun wake() {
            button.removeCallbacks(dim)
            button.animate().cancel()
            button.alpha = 1f
            button.postDelayed(dim, AWAKE)
        }
        /** Puts it at a share of the way across and down the screen. */
        fun put(across: Float, down: Float) {
            val parent = button.parent as? View ?: return
            button.translationX = across.coerceIn(0f, 1f) * maxOf(0, parent.width - button.width)
            button.translationY = down.coerceIn(0f, 1f) * maxOf(0, parent.height - button.height)
        }
        button.addOnLayoutChangeListener { _, _, _, _, _, _, _, _, _ ->
            put(prefs.getFloat("across", 0.5f), prefs.getFloat("down", 0f))
        }
        var fromX = 0f
        var fromY = 0f
        var downX = 0f
        var downY = 0f
        var carried = false
        button.setOnTouchListener { view, event ->
            wake()
            when (event.actionMasked) {
                MotionEvent.ACTION_DOWN -> {
                    downX = event.rawX
                    downY = event.rawY
                    fromX = view.translationX
                    fromY = view.translationY
                    carried = false
                    view.isPressed = true
                }
                MotionEvent.ACTION_MOVE -> {
                    val parent = view.parent as View
                    if (hypot(event.rawX - downX, event.rawY - downY) > slop) carried = true
                    if (carried) {
                        val wide = maxOf(1, parent.width - view.width)
                        val high = maxOf(1, parent.height - view.height)
                        put((fromX + event.rawX - downX) / wide, (fromY + event.rawY - downY) / high)
                    }
                }
                MotionEvent.ACTION_UP -> {
                    view.isPressed = false
                    val parent = view.parent as View
                    if (!carried) {
                        view.performClick()
                    } else {
                        prefs.edit()
                            .putFloat("across", view.translationX / maxOf(1, parent.width - view.width))
                            .putFloat("down", view.translationY / maxOf(1, parent.height - view.height))
                            .apply()
                    }
                }
                MotionEvent.ACTION_CANCEL -> view.isPressed = false
            }
            true
        }
        wake()
    }
}
