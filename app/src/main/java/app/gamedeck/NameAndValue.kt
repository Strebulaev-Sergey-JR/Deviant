package app.gamedeck

import android.content.Context
import android.view.Gravity
import android.view.View
import android.widget.LinearLayout
import android.widget.TextView

/**
 * A row's name and what is chosen in it: on one line where both fit in whole, else the second under
 * the first. Beside a long choice a name would otherwise be broken inside its words.
 */
class NameAndValue(context: Context, private val name: TextView, private val value: TextView) : LinearLayout(context) {
    init {
        addView(name, LayoutParams(-2, -2))
        addView(value, LayoutParams(-2, -2))
    }

    override fun onMeasure(widthMeasureSpec: Int, heightMeasureSpec: Int) {
        val free = View.MeasureSpec.UNSPECIFIED
        name.measure(free, free)
        value.measure(free, free)
        val between = (8 * resources.displayMetrics.density).toInt()
        val beside = value.visibility == View.GONE ||
            name.measuredWidth + between + value.measuredWidth <= View.MeasureSpec.getSize(widthMeasureSpec)
        orientation = if (beside) HORIZONTAL else VERTICAL
        (name.layoutParams as LayoutParams).run {
            width = if (beside) 0 else -2
            weight = if (beside) 1f else 0f
        }
        (value.layoutParams as LayoutParams).run {
            marginStart = if (beside) between else 0
            gravity = if (beside) Gravity.CENTER_VERTICAL else Gravity.START
        }
        super.onMeasure(widthMeasureSpec, heightMeasureSpec)
    }
}
