package app.gamedeck.stores

import android.content.Context
import java.io.File
import java.io.IOException

/**
 * How long and when the games of Epic and GOG were played on this phone, which their stores do not
 * tell. Steam's times are Steam's own. Written by the game's process and read by the app's.
 */
object PlayLog {
    class Played(val seconds: Long, val last: Long) {
        val minutes get() = (seconds / 60).toInt()
    }

    private fun file(context: Context, appId: Int) = File(context.filesDir, "played/$appId")

    fun read(context: Context, appId: Int): Played = try {
        val (seconds, last) = file(context, appId).readText().split('\n')
        Played(seconds.toLong(), last.toLong())
    } catch (e: Exception) {
        Played(0, 0)
    }

    /** [seconds] more of it were played, just now. */
    @Synchronized
    fun add(context: Context, appId: Int, seconds: Long) {
        try {
            val before = read(context, appId)
            val file = file(context, appId)
            file.parentFile?.mkdirs()
            val whole = File(file.path + ".new")
            whole.writeText("${before.seconds + seconds}\n${System.currentTimeMillis() / 1000}")
            whole.renameTo(file)
        } catch (e: IOException) {
            // A few seconds of a count are not worth a word to the player.
        }
    }
}
