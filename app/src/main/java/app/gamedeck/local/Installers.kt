package app.gamedeck.local

/** What can be told of installers and of what they leave behind, without a phone. */
object Installers {
    /** Where programs are installed, under drive C. A folder of these, or one level in, is a new program's. */
    val PLACES = listOf("", "Program Files", "Program Files (x86)", "GOG Games", "users/steamuser/AppData/Local")

    /** The files that could be a game's installer, the likeliest first. */
    fun candidates(files: List<Pair<String, Long>>): List<Pair<String, Long>> = files
        .filter { (path, _) ->
            val name = path.substringAfterLast('/').lowercase()
            path.count { it == '/' } < 3 && REDIST.none { it in path.lowercase() } &&
                (name.endsWith(".msi") || name.endsWith(".exe") && (name.startsWith("setup") || name.startsWith("install")))
        }
        .sortedWith(compareBy<Pair<String, Long>> { it.first.count { c -> c == '/' } }.thenByDescending { it.second }.thenBy { it.first })

    /** Whether a folder under drive C is Windows' own or of something that games bring along. */
    fun ofWindows(folder: String): Boolean {
        val name = folder.substringAfterLast('/').lowercase()
        return name in WINDOWS || REDIST.any { it in name } || name.startsWith("microsoft") || name.startsWith("windows")
    }

    /**
     * The folders that an installer has made: those of [after] that were not there [before], with
     * only the topmost of each tree. Both are folders under drive C in [PLACES] and one level in.
     */
    fun made(before: Set<String>, after: Set<String>): List<String> {
        val new = after.filter { it !in before && !ofWindows(it) && it !in PLACES }
        return new.filter { folder -> new.none { other -> folder != other && folder.startsWith("$other/") } }.sorted()
    }

    /**
     * The folder under drive C that a program pointed at belongs to: the one under the place where
     * programs go. Null for a program that lies in such a place itself.
     */
    fun folderOf(program: String): String? {
        val place = PLACES.filter { it.isNotEmpty() && program.startsWith("$it/") }.maxByOrNull { it.length }.orEmpty()
        val rest = program.removePrefix(if (place.isEmpty()) "" else "$place/")
        if ('/' !in rest) return null
        val folder = rest.substringBefore('/')
        return if (ofWindows(folder)) null else if (place.isEmpty()) folder else "$place/$folder"
    }

    private val WINDOWS = setOf(
        "windows", "users", "program files", "program files (x86)", "programdata", "common files",
        "internet explorer", "temp", "installer", "package cache", "gamedeck-gone", "steam", "epic games",
        "history", "temporary internet files", "application data",
    )
    private val REDIST = listOf("directx", "vcredist", "vc_redist", "dotnet", ".net", "redist", "_commonredist", "openal", "physx", "mono")
}
