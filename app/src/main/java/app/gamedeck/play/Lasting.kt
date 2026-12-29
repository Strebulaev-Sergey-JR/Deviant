package app.gamedeck.play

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
    } catch (e: IOException) {
        next.delete()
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
