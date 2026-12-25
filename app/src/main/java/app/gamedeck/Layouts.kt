package app.gamedeck

import android.content.Context
import android.util.AttributeSet
import android.view.ViewGroup
import android.widget.FrameLayout
import android.widget.LinearLayout
import kotlin.math.min

/**
 * A rounded banner across the full width, in the shape of Steam's header art unless the screen is
 * too low for that.
 */
class HeroLayout(context: Context, attrs: AttributeSet?) : FrameLayout(context, attrs) {
    init {
        clipToOutline = true
    }

    override fun onMeasure(widthMeasureSpec: Int, heightMeasureSpec: Int) {
        val available = MeasureSpec.getSize(widthMeasureSpec)
        // The library's banner leaves room for the games below it.
        val percent = if (id == R.id.resume) 36 else 50
        val height = min(available * 215 / 460, resources.displayMetrics.heightPixels * percent / 100)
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

/** Puts its children side by side and goes to a new line when the next one does not fit. */
class FlowLayout(context: Context, attrs: AttributeSet?) : ViewGroup(context, attrs) {
    private val gap = (8 * resources.displayMetrics.density).toInt()

    override fun onMeasure(widthMeasureSpec: Int, heightMeasureSpec: Int) {
        val width = MeasureSpec.getSize(widthMeasureSpec)
        val free = MeasureSpec.makeMeasureSpec(0, MeasureSpec.UNSPECIFIED)
        for (i in 0 until childCount) {
            val child = getChildAt(i)
            if (child.visibility != GONE) {
                measureChild(child, MeasureSpec.makeMeasureSpec(width, MeasureSpec.AT_MOST), free)
            }
        }
        setMeasuredDimension(width, arrange(width, place = false))
    }

    override fun onLayout(changed: Boolean, l: Int, t: Int, r: Int, b: Int) {
        arrange(r - l, place = true)
    }

    private fun arrange(width: Int, place: Boolean): Int {
        var x = 0
        var y = 0
        var line = 0
        for (i in 0 until childCount) {
            val child = getChildAt(i)
            if (child.visibility == GONE) continue
            if (x > 0 && x + child.measuredWidth > width) {
                x = 0
                y += line + gap
                line = 0
            }
            if (place) {
                val left = if (layoutDirection == LAYOUT_DIRECTION_RTL) width - x - child.measuredWidth else x
                child.layout(left, y, left + child.measuredWidth, y + child.measuredHeight)
            }
            x += child.measuredWidth + gap
            line = maxOf(line, child.measuredHeight)
        }
        return y + line
    }
}
