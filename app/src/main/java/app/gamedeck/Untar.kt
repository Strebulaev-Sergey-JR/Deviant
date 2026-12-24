package app.gamedeck

import java.io.EOFException
import java.io.File
import java.io.IOException
import java.io.InputStream

private const val BLOCK = 512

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
                val output = if (without.any(name::startsWith)) null else {
                    target.parentFile?.mkdirs()
                    target.outputStream()
                }
                output.use {
                    var left = size
                    while (left > 0) {
                        val count = minOf(left, buffer.size.toLong()).toInt()
                        readFully(input, buffer, count)
                        output?.write(buffer, 0, count)
                        left -= count
                    }
                }
                if (executable && output != null) target.setExecutable(true, true)
                // Data is padded to whole blocks.
                readFully(input, buffer, ((BLOCK - size % BLOCK) % BLOCK).toInt())
            }
            else -> throw IOException("Unexpected entry in the archive: $name")
        }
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
