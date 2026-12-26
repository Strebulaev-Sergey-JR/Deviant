package app.gamedeck

import android.content.Context
import android.util.AttributeSet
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
        var height = min(available * 215 / 460, resources.displayMetrics.heightPixels * percent / 100)
        // Sideways it is low, so that covers are in view under it.
        if (id == R.id.resume && !resources.configuration.isPortrait) height = min(height, (112 * resources.displayMetrics.density).toInt())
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
