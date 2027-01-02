package app.gamedeck.play

/** Deviant's own parts that a game may not get on with, in the order in which they are doubted. */
enum class Own {
    STEAM,
    /** A processor that does not tell of AVX: leaving it out lets the game find it. */
    AVX,
    FAST_SYNC,
    /** The faster translation, where the player has turned it on. */
    TRANSLATION,
    /** Direct3D 12: a game that can also draw with 11 is told to. */
    DIRECT3D,
    /** The saving of memory. */
    SAVING,
    /** All the processor's cores: old games may break with many, so they are shown four. */
    CORES,
    /** Windows 10: the game is told it runs on Windows 7. */
    OLD_WINDOWS,
    /** The resolution that the app chooses: leaving it out draws fewer points. */
    RESOLUTION,
}

/**
 * Finds out which of Deviant's own parts a game does not get on with. After a start that came to
 * nothing the next one does without one of them, and the one left out before is given back. So the
 * one at fault is found, and the game keeps all the others. Only where none of them is it alone, all
 * go. One start counts once, for all of them together.
 */
data class Suspects(
    /** The game went well as soon as it did without them. */
    val guilty: Set<Own> = emptySet(),
    /** Left out for now, to see whether that helps. */
    val out: Set<Own> = emptySet(),
    /** Left out before, which did not help. */
    val tried: Set<Own> = emptySet(),
    /** The game has gone well with them. */
    val cleared: Set<Own> = emptySet(),
    /** The last run ended so soon that one more like it means something. */
    val doubtful: Boolean = false,
    /** The last run did not get the player anywhere, whoever is at fault. */
    val cameToNothing: Boolean = false,
) {
    val without get() = guilty + out

    /** Those of the parts a run [took] that may be at fault if it comes to nothing. */
    fun suspected(took: Set<Own>) = took - cleared

    fun good(took: Set<Own>) = Suspects(guilty = without, cleared = cleared + took)

    /** The run says nothing against them. */
    fun calm() = copy(doubtful = false, cameToNothing = false)

    fun failed(took: Set<Own>): Suspects {
        val open = suspected(took)
        if (open.isEmpty()) return copy(doubtful = false, cameToNothing = true)
        val tried = tried + out
        val next = Own.entries.firstOrNull { it in open && it !in tried }
        return copy(
            out = if (next == null || out.size > 1) open + tried else setOf(next), tried = tried, doubtful = false, cameToNothing = true,
        )
    }

    /** Perhaps the player only looked in and left by the game's own menu. Not twice in a row, though. */
    fun short(took: Set<Own>) = if (doubtful) failed(took) else copy(doubtful = true, cameToNothing = true)
}
