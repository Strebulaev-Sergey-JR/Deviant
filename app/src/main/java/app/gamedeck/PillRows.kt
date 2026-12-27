package app.gamedeck

import android.content.Context
import android.util.AttributeSet
import android.view.View
import android.view.ViewGroup

/**
 * Buttons two or three to a row, of one width in each row, rather than all of them one under another.
 * A button takes a row to itself where its words need it, or where its tag says [ALONE].
 */
class PillRows(context: Context, attributes: AttributeSet? = null) : ViewGroup(context, attributes) {
    /** In a window's buttons the main one is first: above the others, and at the right end of a row. */
    var mainLast = false

    private var rows = emptyList<List<View>>()
    private val gap = px(8)

    override fun generateLayoutParams(attributes: AttributeSet?): LayoutParams = MarginLayoutParams(context, attributes)

    override fun onMeasure(widthSpec: Int, heightSpec: Int) {
        val width = MeasureSpec.getSize(widthSpec)
        val room = width - paddingLeft - paddingRight
        val shown = (0 until childCount).map(::getChildAt).filter { it.visibility != GONE }
        val unbound = MeasureSpec.makeMeasureSpec(0, MeasureSpec.UNSPECIFIED)
        val wanted = shown.associateWith {
            it.measure(unbound, unbound)
            it.measuredWidth
        }
        fun cell(count: Int) = (room - (count - 1) * gap) / count
        val found = ArrayList<MutableList<View>>()
        for (child in shown) {
            val row = found.lastOrNull()
            val joins = row != null && row.size < MOST && child.tag != ALONE && row.none { it.tag == ALONE } &&
                (row + child).all { wanted.getValue(it) <= cell(row.size + 1) }
            if (joins) row!!.add(child) else found.add(mutableListOf(child))
        }
        rows = found
        var height = paddingTop + paddingBottom + (found.size - 1).coerceAtLeast(0) * gap
        for (row in found) {
            val across = MeasureSpec.makeMeasureSpec(cell(row.size), MeasureSpec.EXACTLY)
            for (child in row) {
                val tall = child.layoutParams.height
                child.measure(across, if (tall > 0) MeasureSpec.makeMeasureSpec(tall, MeasureSpec.EXACTLY) else unbound)
            }
            // As tall as the tallest of the row.
            val most = row.maxOf { it.measuredHeight }
            for (child in row) child.measure(across, MeasureSpec.makeMeasureSpec(most, MeasureSpec.EXACTLY))
            height += most
        }
        setMeasuredDimension(width, height)
        // A window keeps for its buttons only the least height they say they can do with.
        if (minimumHeight != height) minimumHeight = height
    }

    override fun onLayout(changed: Boolean, left: Int, top: Int, right: Int, bottom: Int) {
        var y = paddingTop
        for (row in rows) {
            var x = paddingLeft
            for (child in if (mainLast) row.asReversed() else row) {
                child.layout(x, y, x + child.measuredWidth, y + child.measuredHeight)
                x += child.measuredWidth + gap
            }
            y += row.first().measuredHeight + gap
        }
    }

    companion object {
        const val ALONE = "alone"
        private const val MOST = 3
    }
}
