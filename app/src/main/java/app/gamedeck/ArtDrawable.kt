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

    init {
        // Sends the pixels to the GPU ahead of the first frame that needs them.
        picture.prepareToDraw()
    }

    val bytes get() = picture.byteCount + blurred.byteCount

    /**
     * A true blur of a copy small enough to make quickly. A blur has no detail to lose, so stretched
     * over a screen it stays smooth, where a picture merely shrunk to a few pixels shows blocks.
     */
    private fun blur(source: Bitmap): Bitmap {
        var small = source
        // By halves, each of which averages all the pixels it takes in.
        while (small.width >= BLUR_WIDTH * 2) {
            val next = Bitmap.createScaledBitmap(small, small.width / 2, max(1, small.height / 2), true)
            if (small !== source) small.recycle()
            small = next
        }
        val width = small.width
        val height = small.height
        var from = IntArray(width * height)
        small.getPixels(from, 0, width, 0, 0, width, height)
        if (small !== source) small.recycle()
        var to = IntArray(from.size)
        val radius = max(1, width / 24)
        // Three passes of plain averaging come out as good as a Gaussian blur. Each pass goes along
        // the rows and writes them as columns, so two of them turn the picture back.
        repeat(3) {
            average(from, to, width, height, radius)
            average(to, from, height, width, radius)
        }
        return Bitmap.createBitmap(from, width, height, Bitmap.Config.ARGB_8888)
    }

    private fun average(from: IntArray, to: IntArray, width: Int, height: Int, radius: Int) {
        val count = radius * 2 + 1
        for (y in 0 until height) {
            val row = y * width
            var red = 0
            var green = 0
            var blue = 0
            fun take(x: Int, sign: Int) {
                val pixel = from[row + x.coerceIn(0, width - 1)]
                red += sign * (pixel shr 16 and 0xFF)
                green += sign * (pixel shr 8 and 0xFF)
                blue += sign * (pixel and 0xFF)
            }
            for (x in -radius..radius) take(x, 1)
            for (x in 0 until width) {
                to[x * height + y] = (0xFF shl 24) or (red / count shl 16) or (green / count shl 8) or (blue / count)
                take(x + radius + 1, 1)
                take(x - radius, -1)
            }
        }
    }

    private companion object {
        const val BLUR_WIDTH = 240
    }
}

/**
 * Shows the whole picture, never cut or distorted. Where the frame has another shape, the rest of
 * it is filled with the same picture, blurred. The picture stands in the middle, its edges clean.
 */
class ArtDrawable(private val art: Art) : Drawable() {
    // Dithered, or the slow gradients of a blur show as bands.
    private val paint = Paint(Paint.FILTER_BITMAP_FLAG or Paint.DITHER_FLAG)
    private val whole = Rect(0, 0, art.picture.width, art.picture.height)

    // Worked out when the size changes, so drawing a frame allocates nothing.
    private val shown = RectF()
    private val behind = RectF()
    private var framed = false

    override fun onBoundsChange(bounds: Rect) {
        val width = bounds.width().toFloat()
        val height = bounds.height().toFloat()
        val fit = min(width / whole.width(), height / whole.height())
        centre(shown, whole.width() * fit, whole.height() * fit)
        // Under a picture that fills the frame the background would never be seen.
        framed = shown.width() < width - 1 || shown.height() < height - 1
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
        canvas.drawBitmap(art.picture, whole, shown, paint)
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
}
