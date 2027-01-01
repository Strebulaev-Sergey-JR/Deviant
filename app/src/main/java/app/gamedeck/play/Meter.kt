package app.gamedeck.play

import android.annotation.SuppressLint
import android.app.ActivityManager
import android.content.Context
import android.content.Intent
import android.content.IntentFilter
import android.os.BatteryManager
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

    /** The times between the pictures of the last ten seconds or so, in nanoseconds. */
    private val gaps = ArrayDeque<Long>()
    private var counted = 0L
    private var drew = false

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
        val said = ArrayList<String>(4)
        if (wanted.showFps) {
            // Those of the last second or so; none since the last look is a game that stands.
            val times = Frames.after(seen - SPAN)
            val fresh = times.lastOrNull()?.let { it > seen } == true
            seen = times.lastOrNull() ?: seen
            drew = drew || fresh
            for (time in times) {
                if (time <= counted) continue
                // A long stand, such as a loading screen, is no slow frame of the game.
                if (counted != 0L && time - counted < SPAN / 2) gaps.addLast(time - counted)
                counted = time
            }
            while (gaps.size > KEPT) gaps.removeFirst()
            // Where nothing tells of the game's frames, no number is made up.
            said += if (drew) context.getString(R.string.meter_fps, if (fresh) Frames.rate(times).toInt() else 0) else "FPS —"
            if (gaps.size >= LEAST) {
                val worst = gaps.sortedDescending().take(maxOf(1, gaps.size / 100))
                said += context.getString(R.string.meter_low, (SPAN / worst.average()).toInt())
            }
            // Of the battery, which is what Android tells an app about the phone's warmth.
            val warmth = context.registerReceiver(null, IntentFilter(Intent.ACTION_BATTERY_CHANGED))
                ?.getIntExtra(BatteryManager.EXTRA_TEMPERATURE, 0) ?: 0
            if (warmth > 0) said += "${warmth / 10} °C"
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
        const val KEPT = 900
        const val LEAST = 100
    }
}
