package app.gamedeck.play

import android.app.Activity
import android.content.ContentValues
import android.graphics.Bitmap
import android.os.Environment
import android.os.Handler
import android.os.Looper
import android.provider.MediaStore
import android.util.Log
import android.view.PixelCopy
import app.gamedeck.R
import app.gamedeck.toast
import java.io.IOException
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale

/** The game's picture, without the buttons over it, put among the phone's pictures. */
object Screenshot {
    /** A picture the game made itself, kept with the others. */
    fun keep(activity: Activity, title: String, picture: Bitmap) {
        Thread {
            val saved = save(activity, title, picture)
            activity.runOnUiThread { activity.toast(if (saved) R.string.screenshot_saved else R.string.screenshot_failed) }
        }.start()
    }

    fun take(activity: Activity, title: String, desktop: Desktop?) {
        val surface = desktop?.surface()
        val main = Handler(Looper.getMainLooper())
        val view = activity.window.decorView
        fun keep(picture: Bitmap) {
            Thread {
                val saved = save(activity, title, picture)
                main.post { activity.toast(if (saved) R.string.screenshot_saved else R.string.screenshot_failed) }
            }.start()
        }
        fun finish(result: Int, picture: Bitmap) {
            if (result == PixelCopy.SUCCESS) return keep(picture)
            Log.w(TAG, "no screenshot: $result")
            activity.toast(R.string.screenshot_failed)
        }
        try {
            val frame = surface?.let { desktop?.frame(it) }
            if (frame != null) {
                keep(frame)
            } else if (surface != null && surface.holder.surface.isValid) {
                val size = surface.holder.surfaceFrame
                val picture = Bitmap.createBitmap(size.width(), size.height(), Bitmap.Config.ARGB_8888)
                PixelCopy.request(surface, picture, { finish(it, picture) }, main)
            } else {
                // Without 3D everything is in the app's own window.
                val picture = Bitmap.createBitmap(view.width, view.height, Bitmap.Config.ARGB_8888)
                PixelCopy.request(activity.window, picture, { finish(it, picture) }, main)
            }
        } catch (e: IllegalArgumentException) {
            Log.w(TAG, "no screenshot", e)
            activity.toast(R.string.screenshot_failed)
        }
    }

    private fun save(activity: Activity, title: String, picture: Bitmap): Boolean {
        val time = SimpleDateFormat("yyyy-MM-dd HH-mm-ss", Locale.US).format(Date())
        val name = title.filter { it.isLetterOrDigit() || it == ' ' }.trim().ifEmpty { "Deviant" }
        val values = ContentValues().apply {
            put(MediaStore.Images.Media.DISPLAY_NAME, "$name $time.jpg")
            put(MediaStore.Images.Media.MIME_TYPE, "image/jpeg")
            put(MediaStore.Images.Media.RELATIVE_PATH, "${Environment.DIRECTORY_PICTURES}/Deviant")
            put(MediaStore.Images.Media.IS_PENDING, 1)
        }
        val resolver = activity.contentResolver
        return try {
            val place = resolver.insert(MediaStore.Images.Media.EXTERNAL_CONTENT_URI, values) ?: return false
            try {
                val written = resolver.openOutputStream(place)?.use { picture.compress(Bitmap.CompressFormat.JPEG, 92, it) } ?: false
                if (!written) throw IOException("nothing written")
                resolver.update(place, ContentValues().apply { put(MediaStore.Images.Media.IS_PENDING, 0) }, null, null)
                Log.i(TAG, "screenshot saved")
                true
            } catch (e: IOException) {
                resolver.delete(place, null, null)
                throw e
            }
        } catch (e: Exception) {
            Log.w(TAG, "the screenshot was not saved", e)
            false
        }
    }

    private const val TAG = "Deviant"
}
