package app.gamedeck.local

/** What can be told of installers and of what they leave behind, without a phone. */
object Installers {
    /** Where programs are installed, under drive C. A folder of these, or one level in, is a new program's. */
    val PLACES = listOf("", "Program Files", "Program Files (x86)", "GOG Games", "users/steamuser/AppData/Local")

    /** The files that could be a game's installer, the likeliest first. */
    fun candidates(files: List<Pair<String, Long>>): List<Pair<String, Long>> = files
        .filter { (path, _) ->
            val parts = path.lowercase().split('/')
            val name = parts.last()
            parts.size <= 3 && parts.dropLast(1).none(::brought) && BROUGHT_FILES.none { name.startsWith(it) } &&
                (name.endsWith(".msi") || name.endsWith(".exe") && (name.startsWith("setup") || name.startsWith("install")))
        }
        .sortedWith(compareBy<Pair<String, Long>> { it.first.count { c -> c == '/' } }.thenByDescending { it.second }.thenBy { it.first })

    /** Whether a folder is of something that games bring along. */
    private fun brought(folder: String) =
        folder.lowercase().let { name -> name in BROUGHT || "redist" in name || name.startsWith("vcredist") }

    /** Whether a folder under drive C is Windows' own or of something that games bring along. */
    fun ofWindows(folder: String): Boolean {
        val name = folder.substringAfterLast('/').lowercase()
        return name in WINDOWS || brought(name) || name.startsWith("microsoft") || name.startsWith("windows")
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
     * The folders under drive C that a program lies in, below the place where programs go, the
     * topmost first: one of them is its game's. None for a program that lies in such a place itself.
     */
    fun around(program: String): List<String> {
        val place = PLACES.filter { it.isNotEmpty() && program.startsWith("$it/") }.maxByOrNull { it.length }.orEmpty()
        val parts = program.removePrefix(if (place.isEmpty()) "" else "$place/").split('/').dropLast(1)
        return parts.indices.map { (listOf(place) + parts.subList(0, it + 1)).filter(String::isNotEmpty).joinToString("/") }
            .filter { !ofWindows(it) && !ofProfile(it) }
    }

    /** Whether a folder is a user's own, or one that Windows keeps every program's files in there. */
    private fun ofProfile(folder: String): Boolean {
        val parts = folder.lowercase().split('/')
        return parts.first() == "users" && parts.drop(2).all { it in PROFILE }
    }

    private val PROFILE = setOf(
        "appdata", "local", "locallow", "roaming", "desktop", "documents", "my documents", "my games", "downloads",
        "saved games", "start menu", "programs", "music", "pictures", "videos",
    )

    private val WINDOWS = setOf(
        "windows", "users", "program files", "program files (x86)", "programdata", "common files",
        "internet explorer", "temp", "installer", "package cache", "gamedeck-gone", "steam", "epic games",
        "history", "temporary internet files", "application data",
    )
    private val BROUGHT = setOf("directx", "dxsetup", "dotnet", "_commonredist", "openal", "physx", "mono")
    private val BROUGHT_FILES = listOf("vcredist", "vc_redist", "dotnet", "dxsetup", "directx", "physx")
}
