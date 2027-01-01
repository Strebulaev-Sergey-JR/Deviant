package app.gamedeck

import java.io.File
import java.io.IOException

/**
 * One file of the registry of Windows, changed as the text that it is on the disk. To have a Windows
 * program change it, all of Windows would have to start, every time. Wine's server keeps the registry
 * to itself while it runs and writes it as it ends, so it must not run now.
 */
class Registry(private val file: File) {
    private val lines = file.readLines(Charsets.ISO_8859_1).toMutableList()

    private fun head(key: String) = "[${key.replace("\\", "\\\\")}]"

    private fun find(key: String): Int {
        val head = head(key)
        return lines.indexOfFirst { it.startsWith(head, ignoreCase = true) }
    }

    /** The first line that is not of the key at [start] any more. */
    private fun end(start: Int): Int {
        var at = start + 1
        while (at < lines.size && !lines[at].startsWith("[")) at++
        return at
    }

    /** A key's value with a [name], or its nameless one. */
    private fun label(name: String?) = if (name == null) "@=" else "${quoted(name)}="

    /** The words at [name] of [key], or null if there are none. */
    fun text(key: String, name: String?): String? {
        val start = find(key)
        if (start < 0) return null
        return lines.subList(start, end(start)).firstOrNull { it.startsWith(label(name), ignoreCase = true) }
            ?.substring(label(name).length)?.takeIf { it.length > 1 && it.startsWith('"') && it.endsWith('"') }
            ?.run { substring(1, length - 1).replace("\\\\", "\\") }
    }

    /** The number at [name] of [key], or 0 if there is none. */
    fun number(key: String, name: String?): Int {
        val start = find(key)
        if (start < 0) return 0
        return lines.subList(start, end(start)).firstOrNull { it.startsWith(label(name), ignoreCase = true) }
            ?.substring(label(name).length)?.removePrefix("dword:")?.toLongOrNull(16)?.toInt() ?: 0
    }

    fun set(key: String, name: String?, words: String) = write(key, name, quoted(words))

    fun set(key: String, name: String?, number: Int) = write(key, name, "dword:%08x".format(number))

    private fun write(key: String, name: String?, data: String) {
        clear(key, name)
        val start = find(key)
        if (start < 0) {
            lines += listOf("", head(key), label(name) + data)
            return
        }
        // What Wine notes about the key itself comes first.
        var at = start + 1
        while (at < lines.size && lines[at].startsWith("#")) at++
        lines.add(at, label(name) + data)
    }

    /** Takes one value away. */
    fun clear(key: String, name: String?) {
        val start = find(key)
        if (start < 0) return
        val at = (start + 1 until end(start)).firstOrNull { lines[it].startsWith(label(name), ignoreCase = true) } ?: return
        // A long one goes on in the next line.
        while (lines.removeAt(at).endsWith("\\")) if (at >= lines.size) return
    }

    /** Takes a whole key away, not those below it. */
    fun clear(key: String) {
        val start = find(key)
        if (start >= 0) lines.subList(start, end(start)).clear()
    }

    fun save() {
        val next = File(file.path + ".new")
        next.bufferedWriter(Charsets.ISO_8859_1).use { to -> for (line in lines) to.append(line).append('\n') }
        if (!next.renameTo(file)) throw IOException("Cannot write the registry")
    }

    private companion object {
        /** As Wine writes words: what is beyond plain letters by its number. */
        fun quoted(words: String) = buildString {
            append('"')
            for (letter in words) when {
                letter == '\\' || letter == '"' -> append('\\').append(letter)
                letter == '\n' -> append("\\n")
                letter.code < 32 || letter.code > 126 -> append("\\x").append("%04x".format(letter.code))
                else -> append(letter)
            }
            append('"')
        }
    }
}
