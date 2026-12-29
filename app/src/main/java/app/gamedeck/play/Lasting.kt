package app.gamedeck.play

import android.system.ErrnoException
import android.system.Os
import android.system.OsConstants
import java.io.File
import java.io.FileOutputStream
import java.io.IOException

/**
 * Writes what a report is made of so that it is still there after a phone went off in the middle of a
 * game: on the disk before it takes the place of what was there, which is whole until then.
 */
fun File.writeLasting(text: String) {
    val next = File("$path.new")
    try {
        FileOutputStream(next).use {
            it.write(text.toByteArray())
            it.fd.sync()
        }
        if (!next.renameTo(this)) writeText(text)
        // The new name is on the disk only with its folder: without this a phone that goes off brings
        // back what was there before, or nothing.
        else absoluteFile.parentFile?.let(::settle)
    } catch (e: IOException) {
        next.delete()
    }
}

private fun settle(folder: File) {
    try {
        val opened = Os.open(folder.path, OsConstants.O_RDONLY, 0)
        try {
            Os.fsync(opened)
        } finally {
            Os.close(opened)
        }
    } catch (e: ErrnoException) {
        // Then it is as lasting as the phone makes it.
    }
}

/**
 * What is in a file of ours, "" where there is none. A phone that goes off may leave one at its full
 * length with nothing but zero bytes where the last of it was to be: those are left out.
 */
fun File.written(): String = try {
    readText().replace("\u0000", "")
} catch (e: IOException) {
    ""
}
