package app.gamedeck.play

import java.io.File
import java.io.IOException
import java.io.RandomAccessFile

/** What the head of a Windows program says of it. */
class Pe private constructor(val sections: List<String>, val managed: Boolean) {
    companion object {
        /** A program of Windows 3.1, which has no way to run here: 64-bit ARM Wine has no 16-bit Windows. */
        fun sixteenBit(program: File): Boolean = try {
            RandomAccessFile(program, "r").use { file ->
                fun two() = file.read() or (file.read() shl 8)
                if (two() != 0x5A4D) return false
                file.seek(0x3C)
                val head = (two() or (two() shl 16)).toLong()
                if (head <= 0 || head + 2 > file.length()) return false
                file.seek(head)
                two() == 0x454E
            }
        } catch (e: IOException) {
            false
        }

        /** Null for a file that is no Windows program. */
        fun of(program: File): Pe? = try {
            RandomAccessFile(program, "r").use { file ->
                fun two() = file.read() or (file.read() shl 8)
                fun four() = two() or (two() shl 16)
                if (two() != 0x5A4D) return null
                file.seek(0x3C)
                val head = four().toLong()
                file.seek(head)
                if (four() != 0x4550) return null
                file.skipBytes(2)
                val count = two()
                file.skipBytes(12)
                val size = two()
                val optional = head + 24
                file.seek(optional)
                val wide = two() == 0x20B
                // The fifteenth of the directories is of .NET.
                val directory = (if (wide) 112 else 96) + 14 * 8
                var managed = false
                if (directory + 8 <= size) {
                    file.seek(optional + directory)
                    managed = four() != 0
                }
                val sections = (0 until minOf(count, 96)).map { n ->
                    file.seek(optional + size + n * 40L)
                    val name = ByteArray(8)
                    file.readFully(name)
                    String(name, Charsets.ISO_8859_1).trimEnd('\u0000')
                }
                Pe(sections, managed)
            }
        } catch (e: IOException) {
            null
        }
    }
}
