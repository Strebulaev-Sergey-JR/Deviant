package app.gamedeck.play

import android.graphics.Bitmap
import android.graphics.BitmapFactory
import app.gamedeck.light.Picture
import app.gamedeck.light.StatsBook
import java.io.File
import java.io.IOException
import java.net.HttpURLConnection
import java.net.URL
import java.nio.ByteBuffer

/** Players' faces and the pictures of achievements, from where every visitor of Steam's pages gets them. */
class SteamPictures(private val folder: File) {
    /** [face] is what Steam calls the picture; [size] is 's', 'm' or 'l'. */
    fun avatar(face: ByteArray, size: Char): Picture? {
        val name = face.joinToString("") { "%02x".format(it) }
        // Somebody without a picture has zeros, for which Steam keeps a question mark.
        val known = if (name.trim('0').isEmpty()) NOBODY else name
        val end = when (size) {
            's' -> ""
            'm' -> "_medium"
            else -> "_full"
        }
        return picture("https://avatars.steamstatic.com/$known$end.jpg", known + end)
    }

    fun icon(appId: Int, name: String): Picture? {
        if (name.isEmpty() || !name.all { it.isLetterOrDigit() || it in "._-" }) return null
        return picture("https://cdn.steamstatic.com/steamcommunity/public/images/apps/$appId/$name", "$appId-$name")
    }

    private fun picture(address: String, name: String): Picture? {
        val file = File(folder, name)
        val data = if (file.isFile) file.readBytes() else read(address).also { StatsBook.replace(file, it) }
        val bitmap = BitmapFactory.decodeByteArray(data, 0, data.size, BitmapFactory.Options().apply { inPremultiplied = false }) ?: return null
        val whole = if (bitmap.config == Bitmap.Config.ARGB_8888) bitmap else bitmap.copy(Bitmap.Config.ARGB_8888, false)
        // Android keeps red, green, blue and how solid it is in this order, which is what games expect.
        val colours = ByteBuffer.allocate(whole.width * whole.height * 4)
        whole.copyPixelsToBuffer(colours)
        return Picture(whole.width, whole.height, colours.array())
    }

    private fun read(address: String): ByteArray {
        val connection = URL(address).openConnection() as HttpURLConnection
        try {
            connection.connectTimeout = 15_000
            connection.readTimeout = 15_000
            if (connection.responseCode != 200) throw IOException("HTTP ${connection.responseCode}")
            return connection.inputStream.use { it.readBytes() }
        } finally {
            connection.disconnect()
        }
    }

    private companion object {
        const val NOBODY = "fef49e7fa7e1997310d705b2a6158ff8dc1cdfeb"
    }
}
