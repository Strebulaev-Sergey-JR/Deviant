package app.gamedeck

import android.content.Context
import android.util.AttributeSet
import android.widget.FrameLayout

/** A rounded tile in the 2:3 shape of Steam's library art, at any width. */
class PosterLayout(context: Context, attrs: AttributeSet?) : FrameLayout(context, attrs) {
    init {
        clipToOutline = true
    }

    override fun onMeasure(widthMeasureSpec: Int, heightMeasureSpec: Int) {
        val height = MeasureSpec.getSize(widthMeasureSpec) * 3 / 2
        super.onMeasure(widthMeasureSpec, MeasureSpec.makeMeasureSpec(height, MeasureSpec.EXACTLY))
    }
}
