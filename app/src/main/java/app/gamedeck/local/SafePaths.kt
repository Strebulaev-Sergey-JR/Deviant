package app.gamedeck.local

import java.io.IOException

/** Why a tree of files is not taken. */
class TreeException(val kind: Kind) : IOException(kind.name) {
    enum class Kind { UNSAFE, TOO_BIG }
}

/**
 * The one place for the rules about the paths of files that come from outside: archives, folders,
 * torrents. Give it every file and folder of one tree; what [add] returns is safe to join to the
 * folder the tree goes into, on this phone and for Windows.
 *
 * Links and device files have no path rule of their own: whoever reads the source refuses them.
 * [maxFiles] counts folders too, those only implied by a path included.
 */
class TreeCheck(private val maxFiles: Int = 200_000, private val maxBytes: Long = Long.MAX_VALUE) {
    private class Node(val name: String, val directory: Boolean)

    // Keyed by the path as Windows compares names: each character in upper case.
    private val nodes = HashMap<String, Node>()
    private var bytes = 0L

    /**
     * The path with '/' between its parts and without "." and empty parts; a backslash counts as
     * '/'. Empty only for a folder that is the tree's own root. A [size] below zero is not known.
     */
    fun add(path: String, size: Long, directory: Boolean): String {
        if (path.length > MAX_PATH) refuse()
        val slashed = path.replace('\\', '/')
        if (slashed.startsWith('/')) refuse()
        val parts = slashed.split('/').filter { it.isNotEmpty() && it != "." }
        if (parts.isEmpty()) {
            if (!directory) refuse()
            return ""
        }
        parts.forEach(::check)
        val key = StringBuilder()
        for ((index, part) in parts.withIndex()) {
            val last = index == parts.lastIndex
            val folder = !last || directory
            key.append('/')
            for (c in part) key.append(c.uppercaseChar())
            val known = nodes[key.toString()]
            if (known == null) {
                if (nodes.size >= maxFiles) throw TreeException(TreeException.Kind.TOO_BIG)
                nodes[key.toString()] = Node(part, folder)
            } else {
                // Another case of the same name, a file that is also a folder, or a file twice.
                if (known.name != part || known.directory != folder || !folder) refuse()
            }
        }
        if (!directory && size > 0) {
            if (size > maxBytes - bytes) throw TreeException(TreeException.Kind.TOO_BIG)
            bytes += size
        }
        return parts.joinToString("/")
    }

    // ".." is refused by the rule about a dot at the end; ':' covers drive letters and streams.
    private fun check(part: String) {
        if (part.endsWith('.') || part.endsWith(' ')) refuse()
        if (part.any { it.isISOControl() || it in FORBIDDEN }) refuse()
        if (part.toByteArray(Charsets.UTF_8).size > MAX_NAME) refuse()
        val base = part.substringBefore('.').trimEnd(' ').uppercase()
        if (base in RESERVED) refuse()
    }

    private fun refuse(): Nothing = throw TreeException(TreeException.Kind.UNSAFE)

    private companion object {
        const val MAX_PATH = 1000
        const val MAX_NAME = 255
        const val FORBIDDEN = "<>:\"|?*"
        val RESERVED = setOf("CON", "PRN", "AUX", "NUL", "CONIN$", "CONOUT$") +
            ("0123456789\u00b9\u00b2\u00b3".flatMap { listOf("COM$it", "LPT$it") })
    }
}
