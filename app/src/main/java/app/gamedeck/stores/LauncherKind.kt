package app.gamedeck.stores

/** The launcher of another company that a game of Epic says it runs through. */
enum class LauncherKind {
    EA, UBISOFT,
    /** One that Deviant cannot set up. */
    OTHER;

    companion object {
        /** From what Epic says of the game: the three of its notes that name a launcher. Null where none is named. */
        fun of(said: List<String>): LauncherKind? {
            val words = said.filter { it.isNotBlank() }.map { it.lowercase() }
            if (words.isEmpty()) return null
            return when {
                words.any { "ubisoft" in it || "uplay" in it } -> UBISOFT
                words.any { "origin" in it || "ea app" in it || it == "ea" } -> EA
                else -> OTHER
            }
        }
    }
}
