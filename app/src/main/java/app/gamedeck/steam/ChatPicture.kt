package app.gamedeck.steam

import android.content.Context
import android.graphics.drawable.Drawable
import android.util.AttributeSet
import android.widget.ImageView
import app.gamedeck.px
import kotlin.math.max
import kotlin.math.min
import kotlin.math.roundToInt

/**
 * A picture in a message, in its own shape and as large as [widest] by [highest] let it be, so that
 * the bubble is no larger than the picture. A face or a sticker is a square of [side].
 */
class ChatPicture(context: Context, attributes: AttributeSet?) : ImageView(context, attributes) {
    var side = 0
    var widest = 0
    var highest = 0

    /** Told once of a picture that came after its place was given. */
    var arrived: (() -> Unit)? = null

    override fun onMeasure(width: Int, height: Int) {
        if (side > 0) return setMeasuredDimension(side, side)
        val room = if (MeasureSpec.getMode(width) == MeasureSpec.UNSPECIFIED) widest else min(widest, MeasureSpec.getSize(width))
        val wide = drawable?.intrinsicWidth ?: 0
        val high = drawable?.intrinsicHeight ?: 0
        // Until it is read, its shape is not known.
        if (wide <= 0 || high <= 0) return min(room, px(160)).let { setMeasuredDimension(it, it) }
        val scale = min(room.toFloat() / wide, highest.toFloat() / high)
        setMeasuredDimension(max(1, (wide * scale).roundToInt()), max(1, (high * scale).roundToInt()))
    }

    override fun setImageDrawable(drawable: Drawable?) {
        super.setImageDrawable(drawable)
        // An empty bitmap stands in while the picture is read.
        if (drawable != null && drawable.intrinsicWidth > 0) arrived?.also { arrived = null }?.invoke()
    }
}
