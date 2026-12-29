package app.gamedeck

import android.content.Context
import android.system.ErrnoException
import android.system.Os
import app.gamedeck.play.Flight
import java.io.File
import java.io.IOException

/**
 * How games get by with less memory. A quiet thread in every Windows program, see
 * native/wine/keeper.c, moves what the program does not use to a file on the disk, and code of
 * Windows' libraries that was made ready once is shared by all programs and by all later runs.
 */
object Savings {
    /** Code made ready for programs: what was not used for longest goes first. */
    private const val MOST_CODE = 768L shl 20

    private fun moved(context: Context) = File(context.filesDir, "keep")
    private fun code(context: Context) = File(context.filesDir, "code")

    /** What a game's own Direct3D keeps of its textures lies with everything else kept for the game. */
    fun textures(context: Context, appId: Int) = File(context.filesDir, "shaders/$appId/textures")

    fun variables(context: Context): Map<String, String> {
        val moved = moved(context).apply { mkdirs() }
        val code = code(context).apply { mkdirs() }
        val way = way(Flight.timesOff(context))
        return mapOf("GAMEDECK_KEEP" to moved.path, "GAMEDECK_KEEP_CODE" to code.path) +
            if (way == null) emptyMap() else mapOf("GAMEDECK_KEEP_WAY" to way)
    }

    /**
     * A phone whose kernel stops while memory is moved is not asked to move it that way again: first
     * without the makers' file for compressing, then with large memory in a file from the start. See
     * native/wine/keeper.c.
     */
    private fun way(timesOff: Int) = when (timesOff) {
        0 -> null
        1 -> "own"
        else -> "file"
    }

    /** Who took how much memory in large pieces, by the name of the thread. */
    fun taken(s: Map<String, Long>): String {
        val who = s.entries.filter { it.key.startsWith("took:") }.sortedByDescending { it.value }
            .joinToString { "${it.key.substring(5)} ${it.value shr 10} MB" }
        val backed = (s["backed"] ?: 0L) shr 10
        return listOfNotNull(
            if (who.isEmpty()) null else "large memory taken by $who",
            if (backed > 0) "$backed MB of it in a file from the start" else null,
        ).joinToString()
    }

    /** Between two games, when no Windows program runs. */
    fun tidy(context: Context) {
        // Moved memory has no name on the disk and goes with its program; only what it said of it stays.
        moved(context).listFiles().orEmpty().forEach { it.delete() }
        val files = code(context).listFiles().orEmpty().sortedByDescending { it.lastModified() }
        var taken = 0L
        for (file in files) {
            taken += room(file)
            if (taken > MOST_CODE) file.delete()
        }
    }

    /** These files have holes for the code that nobody has needed yet. */
    private fun room(file: File) = try {
        Os.stat(file.path).st_blocks * 512
    } catch (e: ErrnoException) {
        0L
    }

    /** What the thread in the program [pid] last said of itself: names and numbers, sizes in kilobytes. */
    fun of(context: Context, pid: Int): Map<String, Long> = numbers(File(moved(context), "state-$pid"))

    /** Of what is said of the textures these are numbers of things; all else is a size in kilobytes. */
    val TEXTURE_COUNTS = setOf("whole", "small", "away", "left", "back", "shrunk", "gaveup", "quiet", "at")

    /** How many seconds ago that was said, or null where it never was: only a picture sent makes it anew. */
    fun texturesAge(context: Context, appId: Int): Long? =
        File(textures(context, appId), "state").lastModified().takeIf { it > 0 }?.let { (System.currentTimeMillis() - it) / 1000 }

    /** The same of a game's textures, when Deviant's own Direct3D draws it. */
    fun ofTextures(context: Context, appId: Int): Map<String, Long> = numbers(File(textures(context, appId), "state"))

    /** How often each program has put all of its memory away, to be handed to [rested]. */
    fun rests(context: Context): Map<Int, Long> = moved(context).list().orEmpty()
        .mapNotNull { it.removePrefix("state-").toIntOrNull() }
        .filter { File("/proc/$it").exists() }
        .associateWith { of(context, it)["rests"] ?: 0L }

    /** Whether all of these programs have done so once more since [before]. */
    fun rested(context: Context, before: Map<Int, Long>): Boolean {
        val now = rests(context)
        return before.all { (pid, count) -> (now[pid] ?: Long.MAX_VALUE) > count }
    }

    /** How often and how long what loads was held back for the disk, see native/wine/pace-loading.patch. */
    fun paced(s: Map<String, Long>): String {
        val times = s["paced_times"] ?: 0L
        val gave = s["paced_gave"] ?: 0L
        if (times == 0L && gave == 0L) return ""
        val who = s.entries.filter { it.key.startsWith("by:") }.sortedByDescending { it.value }.joinToString { "${it.key.substring(3)} ${it.value} ms" }
        return "held back $times times, ${s["paced_read"] ?: 0L} ms after reading, ${s["paced_take"] ?: 0L} ms taking memory, gave up $gave times ($who)"
    }

    /** What the time at the disk went into, in milliseconds since the program started. */
    fun disk(s: Map<String, Long>) =
        "ms copying ${s["copying"] ?: 0L}, writing ${s["writing"] ?: 0L}, putting in place ${s["replacing"] ?: 0L}"

    private fun numbers(file: File): Map<String, Long> = try {
        file.readText().trim().split(' ').chunked(2).filter { it.size == 2 }.associate { (name, number) -> name to (number.toLongOrNull() ?: 0L) }
    } catch (e: IOException) {
        emptyMap()
    }
}
