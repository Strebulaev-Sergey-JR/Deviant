package app.gamedeck

import android.graphics.Bitmap
import android.graphics.Canvas
import android.graphics.ColorFilter
import android.graphics.LinearGradient
import android.graphics.Paint
import android.graphics.PixelFormat
import android.graphics.PorterDuff
import android.graphics.PorterDuffXfermode
import android.graphics.Rect
import android.graphics.RectF
import android.graphics.Shader
import android.graphics.drawable.Drawable
import kotlin.math.max
import kotlin.math.min

/** A picture and its blurred copy, both made off the main thread. */
class Art(val picture: Bitmap) {
    val blurred: Bitmap = blur(picture)

    init {
        // Sends the pixels to the GPU ahead of the first frame that needs them.
        picture.prepareToDraw()
    }

    val bytes get() = picture.byteCount + blurred.byteCount

    /** Halving down to a few pixels and drawing them stretched and filtered reads as a blur. */
    private fun blur(source: Bitmap): Bitmap {
        var small = source
        while (small.width > 32) {
            val next = Bitmap.createScaledBitmap(small, small.width / 2, max(1, small.height / 2), true)
            if (small !== source) small.recycle()
            small = next
        }
        return small
    }
}

/**
 * Shows the whole picture, never cut or distorted. Where the frame has another shape, the rest of
 * it is filled with the same picture, blurred. The picture stands in the middle; where the blur is
 * left on both sides of it, its edges fade into it.
 */
class ArtDrawable(private val art: Art) : Drawable() {
    private val paint = Paint(Paint.FILTER_BITMAP_FLAG)
    private val whole = Rect(0, 0, art.picture.width, art.picture.height)

    // Worked out when the size changes, so drawing a frame allocates nothing.
    private val shown = RectF()
    private val behind = RectF()
    private var framed = false
    private var faded = false
    private val fade = Paint().apply { xfermode = PorterDuffXfermode(PorterDuff.Mode.DST_IN) }

    override fun onBoundsChange(bounds: Rect) {
        val width = bounds.width().toFloat()
        val height = bounds.height().toFloat()
        val fit = min(width / whole.width(), height / whole.height())
        centre(shown, whole.width() * fit, whole.height() * fit)
        // Under a picture that fills the frame the background would never be seen.
        framed = shown.width() < width - 1 || shown.height() < height - 1
        faded = shown.width() < width - 1
        if (faded) {
            val solid = 0xFF000000.toInt()
            fade.shader = LinearGradient(
                shown.left, 0f, shown.right, 0f,
                intArrayOf(0, solid, solid, 0), floatArrayOf(0f, EDGE, 1 - EDGE, 1f), Shader.TileMode.CLAMP,
            )
        }
        val fill = max(width / art.blurred.width, height / art.blurred.height)
        centre(behind, art.blurred.width * fill, art.blurred.height * fill)
    }

    override fun draw(canvas: Canvas) {
        if (framed) {
            canvas.save()
            canvas.clipRect(bounds)
            canvas.drawBitmap(art.blurred, null, behind, paint)
            canvas.drawColor(0x40000000)
            canvas.restore()
        }
        if (faded) canvas.saveLayer(shown, null)
        canvas.drawBitmap(art.picture, whole, shown, paint)
        if (faded) {
            canvas.drawRect(shown, fade)
            canvas.restore()
        }
    }

    private fun centre(into: RectF, width: Float, height: Float) {
        val left = bounds.exactCenterX() - width / 2
        val top = bounds.exactCenterY() - height / 2
        into.set(left, top, left + width, top + height)
    }

    override fun setAlpha(alpha: Int) {
        paint.alpha = alpha
    }

    override fun setColorFilter(filter: ColorFilter?) {
        paint.colorFilter = filter
    }

    @Deprecated("Deprecated in Android")
    override fun getOpacity() = PixelFormat.OPAQUE

    private companion object {
        /** How much of the picture's width fades at each of its sides. */
        const val EDGE = 0.08f
    }
}
