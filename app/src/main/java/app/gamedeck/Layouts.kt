package app.gamedeck

import android.content.Context
import android.util.AttributeSet
import android.widget.FrameLayout
import android.widget.LinearLayout
import kotlin.math.min

/** A rounded banner in the shape of Steam's header art, never taller than a third or so of the screen. */
class HeroLayout(context: Context, attrs: AttributeSet?) : FrameLayout(context, attrs) {
    init {
        clipToOutline = true
    }

    override fun onMeasure(widthMeasureSpec: Int, heightMeasureSpec: Int) {
        val width = MeasureSpec.getSize(widthMeasureSpec)
        val height = min(width * 215 / 460, resources.displayMetrics.heightPixels * 36 / 100)
        super.onMeasure(widthMeasureSpec, MeasureSpec.makeMeasureSpec(height, MeasureSpec.EXACTLY))
    }
}

/** A page column that stays readable on a wide screen. */
class ColumnLayout(context: Context, attrs: AttributeSet?) : LinearLayout(context, attrs) {
    override fun onMeasure(widthMeasureSpec: Int, heightMeasureSpec: Int) {
        val limit = (560 * resources.displayMetrics.density).toInt()
        val width = min(MeasureSpec.getSize(widthMeasureSpec), limit)
        super.onMeasure(MeasureSpec.makeMeasureSpec(width, MeasureSpec.EXACTLY), heightMeasureSpec)
    }
}
