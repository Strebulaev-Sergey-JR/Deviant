package app.gamedeck

import android.content.res.Resources
import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.graphics.Canvas
import android.graphics.Paint
import android.graphics.PorterDuff
import android.graphics.PorterDuffXfermode
import android.graphics.RectF
import android.graphics.drawable.AnimationDrawable
import android.graphics.drawable.BitmapDrawable
import java.io.ByteArrayOutputStream
import java.io.DataOutputStream
import java.io.File
import java.nio.ByteBuffer
import java.util.zip.CRC32

/**
 * Moving PNGs, which is what Steam's stickers are and what Android shows only the first frame of.
 * Each frame is made a PNG of its own, decoded, and laid on the ones before it as the file says.
 */
object Apng {
    private class Frame(
        val width: Int,
        val height: Int,
        val x: Int,
        val y: Int,
        val milliseconds: Int,
        val dispose: Int,
        val blend: Int,
    ) {
        val data = ByteArrayOutputStream()
    }

    private val SIGNATURE = byteArrayOf(-119, 80, 78, 71, 13, 10, 26, 10)
    private const val MOST_BYTES = 4_000_000
    private const val MOST_PIXELS = 16_000_000L

    /** The animation in [file], or null if it is not a moving PNG. Not for the main thread. */
    fun read(file: File, resources: Resources): AnimationDrawable? = runCatching {
        if (file.length() > MOST_BYTES) return null
        val bytes = file.readBytes()
        if (bytes.size < 8 || !bytes.copyOf(8).contentEquals(SIGNATURE)) return null
        var header: ByteArray? = null
        var moving = false
        // What every frame needs to be read: the colours and what is clear.
        val shared = ByteArrayOutputStream()
        val frames = ArrayList<Frame>()
        val input = ByteBuffer.wrap(bytes, 8, bytes.size - 8)
        while (input.remaining() >= 12) {
            val length = input.int
            val type = String(ByteArray(4).also { input.get(it) }, Charsets.US_ASCII)
            val data = ByteArray(length).also { input.get(it) }
            input.int
            when (type) {
                "IHDR" -> header = data
                "acTL" -> moving = true
                "PLTE", "tRNS" -> chunk(shared, type, data)
                "fcTL" -> frames += ByteBuffer.wrap(data).let {
                    it.int
                    val width = it.int
                    val height = it.int
                    val x = it.int
                    val y = it.int
                    val top = it.short.toInt() and 0xFFFF
                    val bottom = (it.short.toInt() and 0xFFFF).takeIf { b -> b > 0 } ?: 100
                    Frame(width, height, x, y, (top * 1000 / bottom).coerceAtLeast(20), it.get().toInt(), it.get().toInt())
                }
                "IDAT" -> frames.lastOrNull()?.data?.write(data)
                "fdAT" -> frames.lastOrNull()?.data?.write(data, 4, data.size - 4)
            }
        }
        val first = header ?: return null
        val width = ByteBuffer.wrap(first).getInt(0)
        val height = ByteBuffer.wrap(first).getInt(4)
        if (!moving || frames.size < 2 || width.toLong() * height * frames.size > MOST_PIXELS) return null

        val whole = Bitmap.createBitmap(width, height, Bitmap.Config.ARGB_8888)
        val canvas = Canvas(whole)
        val clear = Paint().apply { xfermode = PorterDuffXfermode(PorterDuff.Mode.CLEAR) }
        val animation = AnimationDrawable()
        for (frame in frames) {
            val png = ByteArrayOutputStream()
            png.write(SIGNATURE)
            val own = first.copyOf()
            ByteBuffer.wrap(own).putInt(0, frame.width).putInt(4, frame.height)
            chunk(png, "IHDR", own)
            png.write(shared.toByteArray())
            chunk(png, "IDAT", frame.data.toByteArray())
            chunk(png, "IEND", ByteArray(0))
            val picture = BitmapFactory.decodeByteArray(png.toByteArray(), 0, png.size()) ?: return null

            val x = frame.x.toFloat()
            val y = frame.y.toFloat()
            val area = RectF(x, y, x + frame.width, y + frame.height)
            val before = if (frame.dispose == 2) whole.copy(Bitmap.Config.ARGB_8888, false) else null
            if (frame.blend == 0) canvas.drawRect(area, clear)
            canvas.drawBitmap(picture, x, y, null)
            picture.recycle()
            animation.addFrame(BitmapDrawable(resources, whole.copy(Bitmap.Config.ARGB_8888, false)), frame.milliseconds)
            if (frame.dispose == 1) canvas.drawRect(area, clear)
            if (before != null) {
                whole.eraseColor(0)
                canvas.drawBitmap(before, 0f, 0f, null)
                before.recycle()
            }
        }
        whole.recycle()
        animation.isOneShot = false
        animation
    }.getOrNull()

    private fun chunk(into: ByteArrayOutputStream, type: String, data: ByteArray) {
        val named = type.toByteArray(Charsets.US_ASCII) + data
        DataOutputStream(into).run {
            writeInt(data.size)
            write(named)
            writeInt(CRC32().apply { update(named) }.value.toInt())
        }
    }
}
