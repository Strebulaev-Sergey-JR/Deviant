package app.gamedeck

import android.content.Context
import android.graphics.BlendMode
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.ColorFilter
import android.graphics.LinearGradient
import android.graphics.Paint
import android.graphics.PixelFormat
import android.graphics.RadialGradient
import android.graphics.Rect
import android.graphics.RenderEffect
import android.graphics.Shader
import android.graphics.drawable.Drawable
import android.os.Build
import android.util.AttributeSet
import android.view.View
import android.view.animation.DecelerateInterpolator
import android.widget.ImageView
import kotlin.math.max

/** The app's background: a dark sky with two soft lights of the theme's colours. Still, so it costs nothing at rest. */
class Aurora(private val top: Int, private val bottom: Int, private val one: Int, private val two: Int) : Drawable() {
    // Dithered, or slow gradients show as bands.
    private val sky = Paint(Paint.DITHER_FLAG)
    private val first = Paint(Paint.DITHER_FLAG)
    private val second = Paint(Paint.DITHER_FLAG)

    private fun light(x: Float, y: Float, radius: Float, colour: Int, alpha: Int) = RadialGradient(
        x, y, radius, Color.argb(alpha, Color.red(colour), Color.green(colour), Color.blue(colour)),
        Color.argb(0, Color.red(colour), Color.green(colour), Color.blue(colour)), Shader.TileMode.CLAMP,
    )

    override fun onBoundsChange(bounds: Rect) {
        val width = bounds.width().toFloat()
        val height = bounds.height().toFloat()
        if (width <= 0 || height <= 0) return
        val reach = max(width, height)
        // A black theme stays black where no light falls.
        val strength = if (top == Color.BLACK) 34 else 58
        sky.shader = LinearGradient(0f, 0f, 0f, height, top, bottom, Shader.TileMode.CLAMP)
        first.shader = light(width * 0.05f, 0f, reach * 0.6f, one, strength)
        second.shader = light(width, height * 0.45f, reach * 0.55f, two, strength * 3 / 4)
    }

    override fun draw(canvas: Canvas) {
        canvas.drawRect(bounds, sky)
        canvas.drawRect(bounds, first)
        canvas.drawRect(bounds, second)
    }

    override fun setAlpha(alpha: Int) = Unit
    override fun setColorFilter(filter: ColorFilter?) = Unit

    @Deprecated("Deprecated in Java")
    override fun getOpacity() = PixelFormat.OPAQUE
}

/** A game's art, blurred and fading into the background, behind the head of a page. */
class Backdrop(context: Context, attrs: AttributeSet?) : ImageView(context, attrs) {
    private val fade = Paint().apply { blendMode = BlendMode.DST_IN }

    init {
        scaleType = ScaleType.CENTER_CROP
        importantForAccessibility = IMPORTANT_FOR_ACCESSIBILITY_NO
        imageAlpha = 150
        // Without the blur a small picture drawn large would show its squares.
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
            val radius = px(28).toFloat()
            setRenderEffect(RenderEffect.createBlurEffect(radius, radius, Shader.TileMode.CLAMP))
        } else {
            visibility = GONE
        }
    }

    override fun onSizeChanged(w: Int, h: Int, oldw: Int, oldh: Int) {
        fade.shader = LinearGradient(0f, h * 0.25f, 0f, h.toFloat(), Color.BLACK, Color.TRANSPARENT, Shader.TileMode.CLAMP)
    }

    override fun onDraw(canvas: Canvas) {
        val layer = canvas.saveLayer(0f, 0f, width.toFloat(), height.toFloat(), null)
        super.onDraw(canvas)
        canvas.drawRect(0f, 0f, width.toFloat(), height.toFloat(), fade)
        canvas.restoreToCount(layer)
    }
}

/** Comes into view from a little below. The system's own setting for animations is followed. */
fun View.rise(delay: Long = 0) {
    animate().cancel()
    alpha = 0f
    translationY = px(18).toFloat()
    animate().alpha(1f).translationY(0f).setStartDelay(delay).setDuration(320).setInterpolator(DecelerateInterpolator(2f)).start()
}
