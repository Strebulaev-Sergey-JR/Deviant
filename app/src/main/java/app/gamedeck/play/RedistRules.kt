package app.gamedeck.play

/**
 * Which installers of a game's folder "_CommonRedist" are run, and with which words, so that none of
 * them asks anything. One whose words are not known is not run: a window nobody sees would hold up the
 * start.
 */
object RedistRules {
    /**
     * Folders whose installers are never fetched nor run. DirectX's would put its own XInput and XAudio
     * over Wine's, by which controllers and sound work here; and .NET is what Deviant's engine stands for.
     */
    private val NEVER = setOf("directx", "dotnet")

    /** One installer, by its path in the game's folder. */
    class Step(val path: String, val arguments: List<String>) {
        val msi get() = path.endsWith(".msi", ignoreCase = true)
    }

    class Plan(val run: List<Step>, val left: List<String>)

    /** Whether a file of "_CommonRedist", by its path in the game, is worth having. */
    fun fetched(path: String): Boolean = path.split('/').getOrNull(1)?.lowercase() !in NEVER

    private val YEAR = Regex("20\\d\\d")

    /** The words for [path], or null where it is not run. */
    private fun arguments(path: String): List<String>? {
        val parts = path.lowercase().split('/')
        val name = parts.last()
        if (!name.endsWith(".exe") && !name.endsWith(".msi")) return null
        if (parts.getOrNull(1) in NEVER) return null
        // Windows' own installer is quiet about every package.
        if (name.endsWith(".msi")) return listOf("/qn", "/norestart")
        return when {
            name.startsWith("vcredist") || name.startsWith("vc_redist") -> {
                val year = parts.drop(1).firstNotNullOfOrNull { YEAR.find(it)?.value?.toInt() }
                when {
                    year != null && year < 2010 -> listOf("/q")
                    year != null && year < 2012 || year == null && name.startsWith("vcredist") -> listOf("/q", "/norestart")
                    else -> listOf("/install", "/quiet", "/norestart")
                }
            }
            name.startsWith("oalinst") -> listOf("/silent")
            name.startsWith("physx") -> listOf("/quiet")
            else -> null
        }
    }

    /** What to do with the [paths] of a game's "_CommonRedist", oldest first. */
    fun plan(paths: List<String>): Plan {
        val programs = paths.filter { it.endsWith(".exe", ignoreCase = true) || it.endsWith(".msi", ignoreCase = true) }
            .sortedBy { it.lowercase() }
        val run = ArrayList<Step>()
        val left = ArrayList<String>()
        for (path in programs) {
            val arguments = arguments(path)
            if (arguments == null) left += path else run += Step(path, arguments)
        }
        return Plan(run, left)
    }

    /** How often an installer is begun that never gets to its end. */
    private const val TRIES = 2

    /** Whether the installer [key] still has to run, by the lines noted of earlier ones. */
    fun due(noted: List<String>, key: String): Boolean =
        "done $key" !in noted && noted.count { it == "begun $key" } < TRIES
}
