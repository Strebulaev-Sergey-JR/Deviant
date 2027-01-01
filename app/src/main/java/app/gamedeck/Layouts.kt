package app.gamedeck

import android.content.Context
import android.util.AttributeSet
import android.view.View
import android.view.ViewGroup.MarginLayoutParams
import android.view.WindowInsets
import android.widget.FrameLayout
import android.widget.LinearLayout
import kotlin.math.min

/**
 * A rounded banner across the full width, in the shape of Steam's header art unless the screen is
 * too low for that.
 */
class HeroLayout(context: Context, attrs: AttributeSet?) : FrameLayout(context, attrs) {
    /** The library's banner on a short screen with a download under it: as low as its words allow. */
    var compact = false

    init {
        clipToOutline = true
    }

    override fun onMeasure(widthMeasureSpec: Int, heightMeasureSpec: Int) {
        val available = MeasureSpec.getSize(widthMeasureSpec)
        // The library's banner leaves room for the games below it.
        val percent = if (id == R.id.resume) 40 else 50
        var height = min(available * 215 / 460, resources.displayMetrics.heightPixels * percent / 100)
        // Sideways it is low, so that covers are in view under it.
        if (id == R.id.resume) {
            // A tall phone has room for the picture to lead.
            val most = when {
                compact || !resources.configuration.isPortrait -> 96
                resources.configuration.screenHeightDp < 700 -> 124
                else -> 188
            }
            height = min(height, (most * resources.displayMetrics.density).toInt())
        }
        // A game without art says its name and offers a cover there, all of which must be seen.
        if (id != R.id.resume) height = maxOf(height, (124 * resources.displayMetrics.density).toInt())
        super.onMeasure(widthMeasureSpec, MeasureSpec.makeMeasureSpec(height, MeasureSpec.EXACTLY))
    }
}

/** A column that never grows wider than [limit] dp, so that it stays readable on a wide screen. */
open class ColumnLayout(context: Context, attrs: AttributeSet?, private val limit: Int) : LinearLayout(context, attrs) {
    constructor(context: Context, attrs: AttributeSet?) : this(context, attrs, 600)

    override fun onMeasure(widthMeasureSpec: Int, heightMeasureSpec: Int) {
        val width = min(MeasureSpec.getSize(widthMeasureSpec), (limit * resources.displayMetrics.density).toInt())
        super.onMeasure(MeasureSpec.makeMeasureSpec(width, MeasureSpec.EXACTLY), heightMeasureSpec)
    }
}

/** Fields to type into. */
class FormLayout(context: Context, attrs: AttributeSet?) : ColumnLayout(context, attrs, 400)

/** Two columns side by side. */
class WideLayout(context: Context, attrs: AttributeSet?) : ColumnLayout(context, attrs, 1000)

/**
 * What is opened over a running game, kept clear of the camera and of where the system's bars are.
 * A swipe brings the bars over the game without the window being told their size, so room is left for
 * them whether they are on view or not. A window drawn in the middle takes no more room than is there.
 */
class ClearFrame(context: Context, attrs: AttributeSet?) : FrameLayout(context, attrs) {
    override fun onAttachedToWindow() {
        super.onAttachedToWindow()
        requestApplyInsets()
    }

    override fun onApplyWindowInsets(insets: WindowInsets): WindowInsets {
        val bars = insets.getInsetsIgnoringVisibility(WindowInsets.Type.systemBars() or WindowInsets.Type.displayCutout())
        val margins = getChildAt(0)?.layoutParams as? MarginLayoutParams
        // The window's own margin counts: only what a bar takes past it is added, and a little air.
        fun room(bar: Int, margin: Int) = if (bar > 0) maxOf(0, bar + px(6) - margin) else 0
        setPadding(
            room(bars.left, margins?.leftMargin ?: 0),
            room(bars.top, margins?.topMargin ?: 0),
            room(bars.right, margins?.rightMargin ?: 0),
            room(bars.bottom, margins?.bottomMargin ?: 0),
        )
        return insets
    }

    // A width that was asked for in figures would otherwise reach past the room that is left.
    override fun measureChildWithMargins(child: View, widthSpec: Int, widthUsed: Int, heightSpec: Int, heightUsed: Int) {
        val lp = child.layoutParams as MarginLayoutParams
        val room = MeasureSpec.getSize(widthSpec) - paddingLeft - paddingRight - lp.leftMargin - lp.rightMargin
        if (lp.width <= room) return super.measureChildWithMargins(child, widthSpec, widthUsed, heightSpec, heightUsed)
        child.measure(
            MeasureSpec.makeMeasureSpec(maxOf(0, room), MeasureSpec.EXACTLY),
            getChildMeasureSpec(heightSpec, paddingTop + paddingBottom + lp.topMargin + lp.bottomMargin, lp.height),
        )
    }
}
