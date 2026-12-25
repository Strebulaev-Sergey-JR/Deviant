package app.gamedeck.light

import java.io.File

/** Files that Steam keeps for a game which does not ask it to: [root] is one of Steam's names for a folder. */
class SaveRule(val root: String, val path: String, val pattern: String, val deep: Boolean) {
    /** Which system it is for, or none for all. */
    fun line() = listOf(root, path, pattern, if (deep) "1" else "0").joinToString("\t")

    companion object {
        fun read(line: String) = line.split('\t').takeIf { it.size == 4 }?.let { SaveRule(it[0], it[1], it[2], it[3] == "1") }
    }
}

/**
 * Where a game's saves lie on the phone. Steam's cloud names a file by a folder known to every PC,
 * in percent signs, and the way from there; those without are what the game gave to Steam itself.
 */
class SavePlaces(windows: File, game: File, private val own: File, private val rules: List<SaveRule>, user: Long) {
    private val home = File(windows, "users/steamuser")
    private val roots = mapOf(
        "gameinstall" to game,
        "winmydocuments" to File(home, "Documents"),
        "winappdatalocal" to File(home, "AppData/Local"),
        "winappdatalocallow" to File(home, "AppData/LocalLow"),
        "winappdataroaming" to File(home, "AppData/Roaming"),
        "winsavedgames" to File(home, "Saved Games"),
        "winprogramdata" to File(windows, "ProgramData"),
        "windowshome" to home,
    )
    private val names = mapOf(
        "{64bitsteamid}" to user.toString(),
        "{steam3accountid}" to (user and 0xffffffffL).toString(),
    )

    private fun plain(path: String) = names.entries.fold(path.replace('\\', '/')) { text, (name, value) -> text.replace(name, value, true) }

    /** The same for a name from Steam and for one made here, however either is written. */
    fun key(name: String): String = plain(name).lowercase()

    /** The file for a name in Steam's cloud, or null for one that has no place here or leads out of it. */
    fun file(name: String): File? {
        val path = plain(name)
        val root = if (path.startsWith("%")) roots[path.substring(1).substringBefore('%').lowercase()] ?: return null else own
        val parts = (if (path.startsWith("%")) path.substring(1).substringAfter('%') else path).split('/').filter { it.isNotEmpty() }
        if (parts.isEmpty() || parts.any { it == "." || it == ".." || ':' in it || '\u0000' in it }) return null
        return parts.fold(root, ::inside)
    }

    /** Windows does not mind the case of a name. */
    private fun inside(folder: File, name: String): File {
        val exact = File(folder, name)
        if (exact.exists()) return exact
        return folder.listFiles()?.firstOrNull { it.name.equals(name, ignoreCase = true) } ?: exact
    }

    /** Every save on the phone by its name in Steam's cloud. */
    fun all(): Map<String, File> {
        val found = LinkedHashMap<String, File>()
        own.walkTopDown().filter { it.isFile && !it.name.endsWith(UNFINISHED) }
            .forEach { found[it.relativeTo(own).invariantSeparatorsPath] = it }
        for (rule in rules) {
            val root = roots[rule.root.lowercase()] ?: continue
            val path = plain(rule.path).split('/').filter { it.isNotEmpty() && it != "." }
            if (".." in path) continue
            val folder = path.fold(root, ::inside)
            val pattern = wildcard(rule.pattern)
            folder.walkTopDown().maxDepth(if (rule.deep) DEEPEST else 1).filter { it.isFile && pattern.matches(it.name) }.forEach {
                val way = (path + it.relativeTo(folder).invariantSeparatorsPath).joinToString("/")
                found["%${rule.root}%$way"] = it
            }
        }
        return found
    }

    private fun wildcard(pattern: String): Regex {
        if (pattern.isEmpty() || pattern == "*" || pattern == "*.*") return Regex(".*")
        return Regex(pattern.map { if (it == '*') ".*" else if (it == '?') "." else Regex.escape(it.toString()) }.joinToString(""), RegexOption.IGNORE_CASE)
    }

    companion object {
        /** How a library ends the name of a file it is still writing. */
        const val UNFINISHED = ".gamedeck-new"
        private const val DEEPEST = 12
    }
}
