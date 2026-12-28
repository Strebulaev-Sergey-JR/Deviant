package app.gamedeck.local

import java.security.MessageDigest

/** What can be told of the player's own games without a phone. */
object OwnRules {
    /** The numbers of own games are this and below, so that the source is read from the number. */
    const val FIRST = -1_000_000_000

    /** Stands for the one game whose files are still on their way: its number is told by them. */
    const val PENDING = Int.MIN_VALUE

    fun own(appId: Int) = appId <= FIRST

    /** A game's name, from the name of the folder or file it was added from. */
    fun name(from: String): String {
        var name = from.substringAfterLast('/').trim()
        name = ARCHIVE.replace(name, "")
        name = name.replace('_', ' ')
        // Dots stand for spaces only where there are none: "Game v1.2" keeps its version.
        if (' ' !in name) name = name.replace(Regex("\\.(?!\\d)"), " ")
        return name.replace(Regex("\\s+"), " ").trim().take(LONGEST)
    }

    /**
     * The programs that could be the game, the likeliest first: one that is called like the game,
     * then one that lies higher up, is not a tool beside it, and is larger.
     */
    fun rank(name: String, programs: List<Pair<String, Long>>): List<Pair<String, Long>> {
        val wanted = letters(name)
        fun alike(path: String): Int {
            val own = letters(path.substringAfterLast('/').substringBeforeLast('.'))
            return when {
                own.isEmpty() || wanted.isEmpty() -> 0
                own == wanted -> 2
                own.length > 3 && (own in wanted || wanted in own) -> 1
                else -> 0
            }
        }
        return programs.sortedWith(
            compareBy<Pair<String, Long>> { (path, _) -> if (TOOLS.any { it in path.substringAfterLast('/').lowercase() }) 1 else 0 }
                .thenByDescending { alike(it.first) }
                .thenBy { (path, _) -> path.count { it == '/' } }
                .thenByDescending { it.second }
                .thenBy { it.first },
        )
    }

    private fun letters(words: String) = words.lowercase().filter(Char::isLetterOrDigit)

    /**
     * The one folder that everything lies in, with a slash after it, or nothing. An archive or a
     * picked folder often holds a single folder with the game in it.
     */
    fun top(files: List<String>): String {
        val first = files.firstOrNull()?.substringBefore('/', "").orEmpty()
        if (first.isEmpty()) return ""
        return if (files.all { it.startsWith("$first/") }) "$first/" else ""
    }

    /**
     * A short mark of a game's files, by their paths and sizes. Games of one engine can have the very
     * same main program; the mark tells them apart, and still knows a game that was patched.
     */
    fun mark(files: List<Pair<String, Long>>): List<Long> {
        val digest = MessageDigest.getInstance("SHA-1")
        return files.map { (path, size) ->
            digest.digest("${path.lowercase()}\n$size".toByteArray()).take(8).fold(0L) { all, byte -> all shl 8 or (byte.toLong() and 0xff) }
        }.sorted().take(MARK)
    }

    /** Whether two marks can be of one game: half of the files of the smaller sample are in both. */
    fun alike(one: List<Long>, other: List<Long>): Boolean {
        if (one.isEmpty() || other.isEmpty()) return true
        // Only as far as both samples reach can they be compared.
        val reach = minOf(one.last(), other.last())
        val a = one.filter { it <= reach }
        val b = other.filter { it <= reach }.toSet()
        return a.count { it in b } * 2 >= minOf(a.size, b.size)
    }

    private const val MARK = 64

    /** A file is written down in pieces of this size, each with its own name. */
    const val PIECE = 64 * 1024 * 1024

    private val ARCHIVE = Regex("(?i)(\\.part0*\\d+)?\\.(zip|7z|rar|exe|msi|torrent)(\\.0*\\d+)?$")
    private val TOOLS = listOf("config", "launcher", "settings", "editor", "server", "benchmark", "updater", "dedicated")
    private const val LONGEST = 80
}

/** Names the pieces of a file while it goes by. */
class PieceHasher(private val piece: Int = OwnRules.PIECE) {
    class Part(val offset: Long, val size: Int, val id: ByteArray)

    private val digest = MessageDigest.getInstance("SHA-1")
    private val parts = ArrayList<Part>()
    private var offset = 0L
    private var held = 0

    fun add(data: ByteArray, from: Int, length: Int) {
        var at = from
        var left = length
        while (left > 0) {
            val take = minOf(left, piece - held)
            digest.update(data, at, take)
            held += take
            at += take
            left -= take
            if (held == piece) close()
        }
    }

    /** All of them, once the whole file has gone by. */
    fun parts(): List<Part> {
        if (held > 0) close()
        return parts
    }

    private fun close() {
        parts += Part(offset, held, digest.digest())
        offset += held
        held = 0
    }
}
