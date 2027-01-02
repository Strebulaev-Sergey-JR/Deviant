package app.gamedeck.play

import java.io.File
import java.io.IOException
import java.io.RandomAccessFile

/**
 * Programs of .NET Core and of .NET 5 and later. Their file for Windows is a small native host, which
 * starts the engine of .NET, brought along or installed, with the library of the same name. Deviant's
 * engine does not stand for that one yet, and it must not run in its place.
 */
object DotNetCore {
    /** What the host of a single-file program has behind the place of its bundle in the file. */
    private val BUNDLE = intArrayOf(
        0x8b, 0x12, 0x02, 0xb9, 0x6a, 0x61, 0x20, 0x38, 0x72, 0x7b, 0x93, 0x02, 0x14, 0xd7, 0xa0, 0x32,
        0x13, 0xf5, 0xb9, 0xe6, 0xef, 0xae, 0x33, 0x18, 0xee, 0x3b, 0x2d, 0xce, 0x24, 0xb3, 0x6a, 0xae,
    ).map { it.toByte() }.toByteArray()

    /** How far into a program its host is looked through. One with the engine inside is some megabytes long. */
    private const val SEARCHED = 16L shl 20
    private const val PIECE = 1 shl 20

    /** Whether a [program] is one of .NET. */
    fun stands(program: File): Boolean {
        val folder = program.parentFile ?: return false
        // The settings of the program, or the engine beside it, whatever starts it.
        return settings(program) != null || Unity.find(folder, "coreclr.dll") != null || bundled(program)
    }

    fun settings(program: File): File? = program.parentFile?.let { Unity.find(it, program.nameWithoutExtension + ".runtimeconfig.json") }

    /** Whether the file is a host with the program's libraries behind it. An empty host has no place for them. */
    private fun bundled(program: File): Boolean = try {
        RandomAccessFile(program, "r").use { file ->
            val end = minOf(file.length(), SEARCHED)
            // The eight bytes of the place and the signature stay together from one piece to the next.
            val over = 8 + BUNDLE.size - 1
            val bytes = ByteArray(PIECE + over)
            var at = 0L
            var found = false
            while (!found && at < end) {
                file.seek(at)
                val length = minOf(bytes.size.toLong(), file.length() - at).toInt()
                file.readFully(bytes, 0, length)
                for (n in 8..length - BUNDLE.size) {
                    if (bytes[n] != BUNDLE[0] || !BUNDLE.indices.all { bytes[n + it] == BUNDLE[it] }) continue
                    if ((n - 8 until n).any { bytes[it] != 0.toByte() }) found = true
                }
                at += PIECE
            }
            found
        }
    } catch (e: IOException) {
        false
    }
}
