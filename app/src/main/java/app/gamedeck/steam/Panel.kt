package app.gamedeck.steam

import android.app.Activity
import android.content.Context
import android.graphics.Canvas
import android.graphics.Paint
import android.os.SystemClock
import android.view.MotionEvent
import android.view.ViewConfiguration
import android.view.View
import android.widget.Button
import android.widget.FrameLayout
import android.widget.ImageView
import android.widget.TextView
import androidx.swiperefreshlayout.widget.SwipeRefreshLayout
import app.gamedeck.R
import app.gamedeck.px
import app.gamedeck.themed
import app.gamedeck.toast
import kotlin.math.abs
import kotlin.math.min
import kotlin.math.sin

/** The shape of what is coming, shown in its place while Steam is asked. */
class Skeleton(private val activity: Activity, private val shelves: Boolean) : View(activity) {
    private val paint = Paint(Paint.ANTI_ALIAS_FLAG).apply { color = activity.themed(R.attr.cardHigh) }

    init {
        setBackgroundColor(activity.themed(R.attr.bgBottom))
        importantForAccessibility = IMPORTANT_FOR_ACCESSIBILITY_NO
    }

    override fun onDraw(canvas: Canvas) {
        paint.alpha = 90 + (120 * abs(sin(SystemClock.uptimeMillis() / 450.0))).toInt()
        // Lines of words are pills, and what stands for a picture has a tile's corners.
        fun block(left: Int, top: Int, width: Int, height: Int) {
            val corner = min(height / 2, px(20)).toFloat()
            canvas.drawRoundRect(left.toFloat(), top.toFloat(), (left + width).toFloat(), (top + height).toFloat(), corner, corner, paint)
        }
        var y = px(12)
        while (y < height) {
            if (shelves) {
                block(px(16), y, px(150), px(18))
                var x = px(16)
                while (x < width) {
                    block(x, y + px(30), px(230), px(160))
                    x += px(240)
                }
                y += px(212)
            } else {
                block(px(12), y + px(6), px(120), px(56))
                block(px(144), y + px(14), (width - px(176)).coerceAtMost(px(260)), px(14))
                block(px(144), y + px(40), px(90), px(12))
                y += px(72)
            }
        }
        postInvalidateDelayed(50)
    }
}

/**
 * The pull that fetches anew, kept to pulls: it lets a row that is being swiped sideways keep the
 * gesture, which the library's own does not, and takes no slanting swipe for a pull.
 */
private class Pull(context: Context) : SwipeRefreshLayout(context) {
    private var held = false
    private var fromX = 0f
    private var fromY = 0f
    private var sideways = false

    override fun requestDisallowInterceptTouchEvent(disallow: Boolean) {
        held = disallow
        parent?.requestDisallowInterceptTouchEvent(disallow)
    }

    override fun onInterceptTouchEvent(event: MotionEvent): Boolean {
        if (event.actionMasked == MotionEvent.ACTION_DOWN) {
            held = false
            sideways = false
            fromX = event.x
            fromY = event.y
        } else if (event.actionMasked == MotionEvent.ACTION_MOVE) {
            val across = abs(event.x - fromX)
            if (across > slop && across > abs(event.y - fromY)) sideways = true
        }
        return !held && !sideways && super.onInterceptTouchEvent(event)
    }

    private val slop = ViewConfiguration.get(context).scaledTouchSlop
}

/**
 * [content] with all that can stand in its way: the skeleton while it is first fetched, the words
 * when there is nothing or it failed, and the pull that fetches it anew.
 */
class Panel(
    private val activity: Activity,
    private val content: View,
    shelves: Boolean,
    atTop: () -> Boolean,
    private val reload: () -> Unit,
) {
    val view = FrameLayout(activity)
    private val pull = Pull(activity)
    private val skeleton = Skeleton(activity, shelves)
    private val state = activity.layoutInflater.inflate(R.layout.page_state, view, false)

    /** Whether [content] has anything to show. */
    var filled = false
        private set

    init {
        pull.addView(content, -1, -1)
        pull.setOnChildScrollUpCallback { _, _ -> !atTop() }
        pull.setColorSchemeColors(activity.themed(R.attr.accent))
        pull.setProgressBackgroundColorSchemeColor(activity.themed(R.attr.cardHigh))
        pull.setOnRefreshListener { reload() }
        view.addView(pull, -1, -1)
        view.addView(skeleton, -1, -1)
        view.addView(state)
        state.findViewById<Button>(R.id.state_retry).setOnClickListener {
            busy()
            reload()
        }
        skeleton.visibility = View.GONE
        state.visibility = View.GONE
    }

    fun busy() {
        state.visibility = View.GONE
        skeleton.visibility = if (filled) View.GONE else View.VISIBLE
        // What is listed stays meanwhile, so the spinner says that something else is on its way.
        if (filled) pull.isRefreshing = true
    }

    fun ready() {
        filled = true
        done()
        content.visibility = View.VISIBLE
        state.visibility = View.GONE
    }

    fun empty(words: Int, icon: Int) {
        filled = false
        done()
        say(activity.getString(words), icon, activity.themed(R.attr.textMuted), retry = false)
    }

    /** What was there before stays; only an empty screen says why it is empty. */
    fun failed(words: Int) {
        val pulled = pull.isRefreshing
        done()
        if (filled) {
            // A pull that fetched nothing says so, or the old would pass for new.
            if (pulled) activity.toast(if (words == R.string.error_network) R.string.showing_old else words)
            return
        }
        say(activity.getString(words), R.drawable.ic_warning, activity.getColor(R.color.caution), retry = true)
    }

    /** As before anything arrived. */
    fun reset() {
        filled = false
        done()
        state.visibility = View.GONE
    }

    fun done() {
        pull.isRefreshing = false
        skeleton.visibility = View.GONE
    }

    private fun say(words: String, icon: Int, tint: Int, retry: Boolean) {
        content.visibility = View.INVISIBLE
        state.visibility = View.VISIBLE
        state.findViewById<TextView>(R.id.state_words).text = words
        state.findViewById<ImageView>(R.id.state_icon).apply {
            setImageResource(icon)
            imageTintList = android.content.res.ColorStateList.valueOf(tint)
        }
        state.findViewById<View>(R.id.state_retry).visibility = if (retry) View.VISIBLE else View.GONE
    }
}
