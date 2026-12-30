package app.gamedeck.play

import android.content.Context
import java.io.File
import java.io.IOException
import java.io.RandomAccessFile
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale

/**
 * Whether the graphics chip is gone for the game. Deviant's own Direct3D says so in Wine's log, and
 * after that the game goes on running with no picture. What the phone's log says just then is kept
 * for the report, as later it has moved on.
 */
class ChipLost(private val context: Context, private val log: File) {
    private var read = 0L
    /** The last picture there was when the loss was seen, or null while there is none to speak of. */
    private var since: Long? = null
    private var told = false

    /**
     * True once: the chip was lost and no picture has come since, a look later. To be asked only once
     * a picture has been shown, from when on the log is this run's.
     */
    fun look(seconds: Long): Boolean {
        if (told) return false
        val last = since
        if (last != null) {
            // Some games take up the chip anew. A picture or two may still have been on their way.
            if (Frames.after(last).size > ON_THEIR_WAY) since = null
            else return true.also { told = true }
        }
        val program = found() ?: return false
        since = Frames.after(0).lastOrNull() ?: 0L
        keep(seconds, program)
        return false
    }

    /** The program that lost the chip, by what has been added to the log since the last look. */
    private fun found(): String? = try {
        RandomAccessFile(log, "r").use { file ->
            // What is left of a log that was cut down has been read: this is asked before the cutting.
            if (file.length() < read) read = file.length()
            var program: String? = null
            while (read < file.length()) {
                file.seek(read)
                val some = ByteArray(minOf(file.length() - read, PIECE).toInt())
                file.readFully(some)
                val text = String(some, Charsets.ISO_8859_1)
                // A line that is still being written waits for the next look.
                val whole = text.lastIndexOf('\n') + 1
                if (whole == 0 && some.size < PIECE) break
                MARK.findAll(text).map { it.groupValues[1] }.firstOrNull { it.lowercase() !in BESIDE }?.let { program = it }
                read += if (whole == 0) some.size else whole
            }
            program
        }
    } catch (e: IOException) {
        null
    }

    private fun keep(seconds: Long, program: String) {
        val time = SimpleDateFormat("HH:mm:ss", Locale.US).format(Date())
        val said = try {
            Runtime.getRuntime().exec(arrayOf("logcat", "-d", "-v", "threadtime", "-t", "$LINES"))
                .inputStream.bufferedReader().useLines { all -> all.map { it.take(300) }.toList() }
        } catch (e: IOException) {
            listOf(e.toString())
        }
        try {
            file(context).writeText((listOf("$time, ${seconds}s into the run, lost to $program") + said).joinToString("\n"))
        } catch (e: IOException) {
            // The game's own log still says that it happened.
        }
    }

    companion object {
        private const val PIECE = 1024 * 1024L
        private const val LINES = 600
        private const val TOLD = 8
        private const val ON_THEIR_WAY = 3
        private val MARK = Regex("gamedeck: the graphics chip is lost to ([^:\\n]+): ")
        private val TELLING = Regex("MESA|TU:|kgsl|[Aa]dreno|[Vv]ulkan|Fatal signal")
        private val BESIDE = setOf("steam.exe", "steamwebhelper.exe", "explorer.exe")

        fun file(context: Context) = File(context.filesDir, "chip-lost")

        /** When it happened, and the last of what the phone's log said of graphics. */
        fun lines(context: Context): List<String> {
            val all = try {
                file(context).readLines()
            } catch (e: IOException) {
                return emptyList()
            }
            if (all.isEmpty()) return emptyList()
            return (all.take(1) + all.drop(1).filter(TELLING::containsMatchIn).takeLast(TOLD)).map { "  ${it.take(200)}" }
        }
    }
}
