package app.gamedeck

import android.content.Context
import android.util.AttributeSet
import android.widget.FrameLayout
import android.widget.LinearLayout
import kotlin.math.min

/**
 * A rounded banner in the exact shape of Steam's header art, so the picture is never cut. Where the
 * screen is too low for the full width, the banner gets narrower instead.
 */
class HeroLayout(context: Context, attrs: AttributeSet?) : FrameLayout(context, attrs) {
    init {
        clipToOutline = true
    }

    override fun onMeasure(widthMeasureSpec: Int, heightMeasureSpec: Int) {
        val available = MeasureSpec.getSize(widthMeasureSpec)
        // The library banner leaves more room below it than the one on a game's own page.
        val percent = if (id == R.id.resume) 36 else 50
        val height = min(available * 215 / 460, resources.displayMetrics.heightPixels * percent / 100)
        val width = min(available, height * 460 / 215)
        super.onMeasure(
            MeasureSpec.makeMeasureSpec(width, MeasureSpec.EXACTLY),
            MeasureSpec.makeMeasureSpec(height, MeasureSpec.EXACTLY),
        )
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
