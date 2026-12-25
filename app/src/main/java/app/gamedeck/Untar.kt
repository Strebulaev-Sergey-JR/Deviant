package app.gamedeck

import java.io.EOFException
import java.io.File
import java.io.IOException
import java.io.InputStream
import java.io.RandomAccessFile

private const val BLOCK = 512

/** What the phone's disk gives out room by. */
private const val PAGE = 4096

/**
 * Unpacks a plain ustar archive of folders and files, which is all the runtime holds. Anything
 * else, or a name that would leave [into], is refused. Files whose name begins with one of [without]
 * are passed over.
 */
fun untar(input: InputStream, into: File, without: List<String> = emptyList()) {
    val header = ByteArray(BLOCK)
    val buffer = ByteArray(256 * 1024)
    while (true) {
        readFully(input, header, BLOCK)
        // A block of zeros ends the archive.
        if (header.all { it == 0.toByte() }) return

        val prefix = text(header, 345, 155)
        val name = text(header, 0, 100).let { if (prefix.isEmpty()) it else "$prefix/$it" }.trimEnd('/')
        if (name.isEmpty() || name.startsWith("/") || name.split('/').any { it.isEmpty() || it == "." || it == ".." }) {
            throw IOException("Unsafe name in the archive")
        }
        val size = text(header, 124, 12).trim().toLong(8)
        val executable = text(header, 100, 8).trim().toInt(8) and 0b001_000_000 != 0
        val target = File(into, name)

        when (header[156].toInt().toChar()) {
            '5' -> if (!target.isDirectory && !target.mkdirs()) throw IOException("Cannot create $name")
            '0', '\u0000' -> {
                if (without.any(name::startsWith)) {
                    skip(input, size, buffer)
                } else {
                    target.parentFile?.mkdirs()
                    writeWithHoles(input, size, target, buffer)
                    if (executable) target.setExecutable(true, true)
                }
                // Data is padded to whole blocks.
                readFully(input, buffer, ((BLOCK - size % BLOCK) % BLOCK).toInt())
            }
            else -> throw IOException("Unexpected entry in the archive: $name")
        }
    }
}

/**
 * Writes [size] bytes of [input] to [target], leaving out pages of nothing but zeros: they read the
 * same and take no room. Windows libraries have many, between their parts.
 */
fun writeWithHoles(input: InputStream, size: Long, target: File, buffer: ByteArray) {
    RandomAccessFile(target, "rw").use { file ->
        file.setLength(0)
        var at = 0L
        while (at < size) {
            val count = minOf(size - at, buffer.size.toLong()).toInt()
            readFully(input, buffer, count)
            var from = 0
            while (from < count) {
                while (from < count && empty(buffer, from, count)) from += PAGE
                var to = from
                while (to < count && !empty(buffer, to, count)) to += PAGE
                if (from < count) {
                    file.seek(at + from)
                    file.write(buffer, from, minOf(to, count) - from)
                }
                from = to
            }
            at += count
        }
        file.setLength(size)
    }
}

private fun empty(buffer: ByteArray, page: Int, count: Int): Boolean {
    for (i in page until minOf(page + PAGE, count)) if (buffer[i] != 0.toByte()) return false
    return true
}

private fun skip(input: InputStream, size: Long, buffer: ByteArray) {
    var left = size
    while (left > 0) {
        val count = minOf(left, buffer.size.toLong()).toInt()
        readFully(input, buffer, count)
        left -= count
    }
}

private fun readFully(input: InputStream, into: ByteArray, length: Int) {
    var done = 0
    while (done < length) {
        val count = input.read(into, done, length - done)
        if (count < 0) throw EOFException("The archive is cut short")
        done += count
    }
}

private fun text(header: ByteArray, offset: Int, length: Int): String {
    var end = offset
    while (end < offset + length && header[end] != 0.toByte()) end++
    return String(header, offset, end - offset, Charsets.UTF_8)
}
