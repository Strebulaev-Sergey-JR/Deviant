package app.gamedeck.steam

import android.graphics.Canvas
import android.graphics.ColorFilter
import android.graphics.Paint
import android.graphics.PixelFormat
import android.graphics.drawable.Drawable

/** A red circle with how many are unread, over the upper right of a tab's picture. */
class CountBadge(count: Int, private val density: Float) : Drawable() {
    private val words = if (count > 99) "99+" else count.toString()
    private val paint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        textAlign = Paint.Align.CENTER
        textSize = 10 * density
        isFakeBoldText = true
    }

    override fun draw(canvas: Canvas) {
        val half = 8 * density
        val wide = maxOf(half, paint.measureText(words) / 2 + 4 * density)
        val x = bounds.exactCenterX() + 14 * density
        val y = bounds.top + 4 * density + half
        paint.color = 0xFFD93025.toInt()
        canvas.drawRoundRect(x - wide, y - half, x + wide, y + half, half, half, paint)
        paint.color = 0xFFFFFFFF.toInt()
        canvas.drawText(words, x, y - (paint.ascent() + paint.descent()) / 2, paint)
    }

    override fun setAlpha(alpha: Int) = Unit

    override fun setColorFilter(filter: ColorFilter?) = Unit

    @Deprecated("Asked only below Android 10")
    override fun getOpacity() = PixelFormat.TRANSLUCENT
}
