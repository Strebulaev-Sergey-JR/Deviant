package app.gamedeck

import android.graphics.Bitmap
import android.graphics.Canvas
import android.graphics.ColorFilter
import android.graphics.Paint
import android.graphics.PixelFormat
import android.graphics.Rect
import android.graphics.RectF
import android.graphics.drawable.Drawable
import kotlin.math.max
import kotlin.math.min

/** A picture and its blurred copy, both made off the main thread. */
class Art(val picture: Bitmap) {
    val blurred: Bitmap = blur(picture)

    val bytes get() = picture.byteCount + blurred.byteCount

    /** Halving down to a few pixels and drawing them stretched and filtered reads as a blur. */
    private fun blur(source: Bitmap): Bitmap {
        var small = source
        while (small.width > 32) {
            small = Bitmap.createScaledBitmap(small, small.width / 2, max(1, small.height / 2), true)
        }
        return small
    }
}

/**
 * Shows the whole picture, never cut or distorted. Where the frame has another shape, the rest of
 * it is filled with the same picture, blurred.
 */
class ArtDrawable(private val art: Art) : Drawable() {
    private val paint = Paint(Paint.FILTER_BITMAP_FLAG)
    private val whole = Rect(0, 0, art.picture.width, art.picture.height)

    override fun draw(canvas: Canvas) {
        val width = bounds.width().toFloat()
        val height = bounds.height().toFloat()
        if (width <= 0 || height <= 0) return
        val fit = min(width / whole.width(), height / whole.height())
        val shown = centred(whole.width() * fit, whole.height() * fit)
        // Under a picture that fills the frame the background would never be seen.
        if (shown.width() < width - 1 || shown.height() < height - 1) {
            val fill = max(width / art.blurred.width, height / art.blurred.height)
            canvas.save()
            canvas.clipRect(bounds)
            canvas.drawBitmap(art.blurred, null, centred(art.blurred.width * fill, art.blurred.height * fill), paint)
            canvas.drawColor(0x40000000)
            canvas.restore()
        }
        canvas.drawBitmap(art.picture, whole, shown, paint)
    }

    private fun centred(width: Float, height: Float): RectF {
        val left = bounds.exactCenterX() - width / 2
        val top = bounds.exactCenterY() - height / 2
        return RectF(left, top, left + width, top + height)
    }

    override fun setAlpha(alpha: Int) {
        paint.alpha = alpha
    }

    override fun setColorFilter(filter: ColorFilter?) {
        paint.colorFilter = filter
    }

    @Deprecated("Deprecated in Android")
    override fun getOpacity() = PixelFormat.OPAQUE
}
