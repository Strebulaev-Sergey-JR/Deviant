package app.gamedeck

import android.content.Context
import android.util.AttributeSet
import android.view.View
import android.view.ViewGroup

/**
 * Buttons only as wide as their words ask, side by side as far as they fit, each row in the middle.
 * One whose tag says [ALONE] has a row to itself.
 */
class PillRows(context: Context, attributes: AttributeSet? = null) : ViewGroup(context, attributes) {
    /** In a window's buttons the main one is first: above the others, and at the right end of a row. */
    var mainLast = false

    private var rows = emptyList<List<View>>()
    private val gap = px(8)

    override fun generateLayoutParams(attributes: AttributeSet?): LayoutParams = MarginLayoutParams(context, attributes)

    private fun across(row: List<View>) = row.sumOf { it.measuredWidth } + (row.size - 1) * gap

    override fun onMeasure(widthSpec: Int, heightSpec: Int) {
        val width = MeasureSpec.getSize(widthSpec)
        val room = width - paddingLeft - paddingRight
        val shown = (0 until childCount).map(::getChildAt).filter { it.visibility != GONE }
        val unbound = MeasureSpec.makeMeasureSpec(0, MeasureSpec.UNSPECIFIED)
        val found = ArrayList<MutableList<View>>()
        for (child in shown) {
            val tall = child.layoutParams.height
            val height = if (tall > 0) MeasureSpec.makeMeasureSpec(tall, MeasureSpec.EXACTLY) else unbound
            child.measure(unbound, height)
            val wide = child.measuredWidth.coerceIn(minOf(px(if (child.tag == ALONE) MAIN else LEAST), room), room)
            child.measure(MeasureSpec.makeMeasureSpec(wide, MeasureSpec.EXACTLY), height)
            val row = found.lastOrNull()
            val joins = row != null && row.size < MOST && child.tag != ALONE && row.none { it.tag == ALONE } &&
                across(row) + gap + wide <= room
            if (joins) row!!.add(child) else found.add(mutableListOf(child))
        }
        rows = found
        val height = paddingTop + paddingBottom + (found.size - 1).coerceAtLeast(0) * gap +
            found.sumOf { row -> row.maxOf { it.measuredHeight } }
        setMeasuredDimension(width, height)
        // A window keeps for its buttons only the least height they say they can do with.
        if (minimumHeight != height) minimumHeight = height
    }

    override fun onLayout(changed: Boolean, left: Int, top: Int, right: Int, bottom: Int) {
        var y = paddingTop
        for (row in rows) {
            var x = paddingLeft + (right - left - paddingLeft - paddingRight - across(row)) / 2
            for (child in if (mainLast) row.asReversed() else row) {
                child.layout(x, y, x + child.measuredWidth, y + child.measuredHeight)
                x += child.measuredWidth + gap
            }
            y += row.maxOf { it.measuredHeight } + gap
        }
    }

    companion object {
        const val ALONE = "alone"
        private const val MOST = 3
        private const val LEAST = 104
        private const val MAIN = 160
    }
}
