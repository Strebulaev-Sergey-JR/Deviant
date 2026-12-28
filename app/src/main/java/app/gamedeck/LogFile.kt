package app.gamedeck

import java.io.File
import java.io.FileOutputStream
import java.io.IOException
import java.io.RandomAccessFile

/**
 * What a log that Windows programs write into may come to. A program that complains with every picture
 * fills the phone in an evening, and a log read whole then takes more memory than there is.
 */
object LogFile {
    private const val MOST = 24L shl 20
    /** What is said at a start tells what runs, and what is said last tells how it went. */
    private const val BEGINNING = 1L shl 20
    private const val END = 4 shl 20

    /**
     * Cuts the middle out of [file] once it is larger than [most]. Those who write into it append, so they
     * go on at its new end; what they say during the cut may be lost.
     */
    fun trim(file: File, most: Long = MOST, beginning: Long = BEGINNING, end: Int = END) {
        if (file.length() <= most) return
        try {
            val last = ByteArray(end)
            RandomAccessFile(file, "rw").use {
                it.seek(it.length() - end)
                it.readFully(last)
                it.setLength(beginning)
            }
            FileOutputStream(file, true).use {
                it.write("\n[a part of the log was left out here]\n".toByteArray())
                it.write(last)
            }
        } catch (e: IOException) {
            // The next look tries again.
        }
    }

    /** At most the last [most] bytes of what [file] has from [from] on. A file that has been cut since then is read from its start. */
    fun end(file: File, most: Int = 1 shl 18, from: Long = 0): String = try {
        RandomAccessFile(file, "r").use {
            val length = it.length()
            val start = maxOf(if (from > length) 0L else from, length - most)
            val bytes = ByteArray((length - start).toInt())
            it.seek(start)
            it.readFully(bytes)
            String(bytes)
        }
    } catch (e: IOException) {
        ""
    }
}
