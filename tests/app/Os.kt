package android.system

import java.io.File
import java.io.FileDescriptor
import java.io.FileInputStream
import java.io.FileOutputStream
import java.nio.ByteBuffer

/** Stands in the place of Android's, with as much of it as the installer calls. */
object Os {
    class Stat(val st_blocks: Long)

    fun stat(path: String): Stat {
        val file = File(path)
        if (!file.exists()) throw ErrnoException(2)
        return Stat((file.length() + 511) / 512)
    }

    // The streams are not closed: that would close the descriptor, which is the caller's.
    fun pread(from: FileDescriptor, bytes: ByteArray, at: Int, count: Int, position: Long): Int =
        FileInputStream(from).channel.read(ByteBuffer.wrap(bytes, at, count), position)

    fun pwrite(to: FileDescriptor, bytes: ByteArray, at: Int, count: Int, position: Long): Int =
        FileOutputStream(to).channel.write(ByteBuffer.wrap(bytes, at, count), position)
}

class ErrnoException(val errno: Int) : Exception("errno $errno")

object OsConstants {
    const val ENOSPC = 28
}
