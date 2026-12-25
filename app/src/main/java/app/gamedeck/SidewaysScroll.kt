package app.gamedeck

import android.content.Context
import android.util.AttributeSet
import android.view.MotionEvent
import android.view.ViewConfiguration
import android.widget.HorizontalScrollView
import kotlin.math.abs

/**
 * A row swiped sideways inside a page scrolled up and down. A finger never moves quite level, so the
 * row holds on to the gesture unless it is clearly meant to go up or down; the plain scroll view
 * gives it to the page as soon as the finger has drifted a little.
 */
class SidewaysScroll @JvmOverloads constructor(context: Context, attributes: AttributeSet? = null) :
    HorizontalScrollView(context, attributes) {
    private val slop = ViewConfiguration.get(context).scaledTouchSlop
    private var fromX = 0f
    private var fromY = 0f
    private var decided = false

    init {
        isHorizontalScrollBarEnabled = false
    }

    override fun dispatchTouchEvent(event: MotionEvent): Boolean {
        when (event.actionMasked) {
            MotionEvent.ACTION_DOWN -> {
                fromX = event.x
                fromY = event.y
                // With nothing to scroll to, the row has no claim on the gesture.
                decided = !canScrollHorizontally(1) && !canScrollHorizontally(-1)
                if (!decided) parent.requestDisallowInterceptTouchEvent(true)
            }
            MotionEvent.ACTION_MOVE -> if (!decided) {
                val across = abs(event.x - fromX)
                val along = abs(event.y - fromY)
                if (across > slop || along > slop) {
                    decided = true
                    // Steeper than sixty degrees is the page being scrolled.
                    if (along > across * 1.7f) parent.requestDisallowInterceptTouchEvent(false)
                }
            }
        }
        return super.dispatchTouchEvent(event)
    }
}
