package app.gamedeck.play

import android.annotation.SuppressLint
import android.app.ActivityManager
import android.content.Context
import android.graphics.Color
import android.graphics.Typeface
import android.text.format.Formatter
import android.view.Gravity
import android.view.View
import android.widget.FrameLayout
import android.widget.TextView
import app.gamedeck.R
import app.gamedeck.px

/**
 * The figures in the corner of a running game: frames a second and the phone's memory in use. The
 * app draws them itself, so that they come and go as soon as they are asked for, whatever draws the game.
 */
@SuppressLint("ViewConstructor")
class Meter(context: Context, private val settings: () -> GameSettings) : TextView(context) {
    private var seen = 0L

    private val tick = object : Runnable {
        override fun run() {
            show()
            postDelayed(this, EVERY)
        }
    }

    init {
        textSize = 10f
        typeface = Typeface.MONOSPACE
        setTextColor(Color.WHITE)
        setShadowLayer(px(2).toFloat(), 0f, 0f, Color.BLACK)
        // Read over whatever the game draws there, which still shows through.
        setBackgroundColor(0x80000000.toInt())
        setPadding(px(6), px(2), px(6), px(2))
        importantForAccessibility = View.IMPORTANT_FOR_ACCESSIBILITY_NO
    }

    /** Into a corner, in from where phones round it off. */
    fun place(corner: Corner) {
        val at = layoutParams as? FrameLayout.LayoutParams ?: return
        val top = corner == Corner.TOP_LEFT || corner == Corner.TOP_RIGHT
        val left = corner == Corner.TOP_LEFT || corner == Corner.BOTTOM_LEFT
        at.gravity = (if (top) Gravity.TOP else Gravity.BOTTOM) or (if (left) Gravity.START else Gravity.END)
        at.setMargins(px(40), px(4), px(40), px(4))
        layoutParams = at
    }

    fun show() {
        val wanted = settings()
        val said = ArrayList<String>(2)
        if (wanted.showFps) {
            // Those of the last second or so; none since the last look is a game that stands.
            val times = Frames.after(seen - SPAN)
            val fresh = times.lastOrNull()?.let { it > seen } == true
            seen = times.lastOrNull() ?: seen
            said += context.getString(R.string.meter_fps, if (fresh) Frames.rate(times).toInt() else 0)
        }
        if (wanted.showMemory) {
            val memory = ActivityManager.MemoryInfo()
            context.getSystemService(ActivityManager::class.java).getMemoryInfo(memory)
            val used = Formatter.formatShortFileSize(context, memory.totalMem - memory.availMem)
            said += "RAM $used / ${Formatter.formatShortFileSize(context, memory.totalMem)}"
        }
        text = said.joinToString("   ")
        visibility = if (said.isEmpty()) View.INVISIBLE else View.VISIBLE
    }

    override fun onAttachedToWindow() {
        super.onAttachedToWindow()
        post(tick)
    }

    override fun onDetachedFromWindow() {
        removeCallbacks(tick)
        super.onDetachedFromWindow()
    }

    private companion object {
        const val EVERY = 500L
        const val SPAN = 1_000_000_000L
    }
}
