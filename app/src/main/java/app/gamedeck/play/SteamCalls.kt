package app.gamedeck.play

import android.content.Context
import app.gamedeck.Games
import java.io.File
import java.io.IOException

/**
 * Which parts of Steam a game calls, read from the names its program carries. It says what a Steam of
 * our own would have to answer for that game.
 */
object SteamCalls {
    private val CALL = Regex("ISteam([A-Za-z]+)_([A-Za-z0-9]+)")
    private const val CHUNK = 1 shl 20
    private const val OVERLAP = 128

    private fun file(context: Context, appId: Int) = File(context.filesDir, "games/$appId.calls")

    /** Each interface on a line with its methods, or nothing before [collect] has run. */
    fun known(context: Context, appId: Int): List<String> =
        file(context, appId).takeIf { it.isFile }?.readLines().orEmpty()

    fun collect(context: Context, appId: Int) {
        val file = file(context, appId)
        if (file.isFile) return
        val calls = sortedMapOf<String, java.util.SortedSet<String>>()
        // Where a game keeps its own code, whatever it was made with.
        Games.folder(context, appId).walkTopDown()
            .filter { it.isFile && (it.name.endsWith(".dll", true) || it.name == "global-metadata.dat") }
            .filter { !it.name.startsWith("steam", true) }
            .forEach { scan(it, calls) }
        // Written even when empty, or every launch would read the whole game again.
        file.writeText(calls.entries.joinToString("\n") { "  ${it.key}: ${it.value.joinToString(" ")}" })
    }

    private fun scan(program: File, calls: MutableMap<String, java.util.SortedSet<String>>) = try {
        program.inputStream().use { input ->
            val buffer = ByteArray(CHUNK + OVERLAP)
            var kept = 0
            while (true) {
                val count = input.read(buffer, kept, CHUNK)
                if (count < 0) break
                val length = kept + count
                for (match in CALL.findAll(String(buffer, 0, length, Charsets.ISO_8859_1))) {
                    calls.getOrPut(match.groupValues[1]) { sortedSetOf() }.add(match.groupValues[2])
                }
                // A name may lie across two pieces.
                kept = minOf(OVERLAP, length)
                buffer.copyInto(buffer, 0, length - kept, length)
            }
        }
    } catch (e: IOException) {
        // A file that cannot be read says nothing.
    }
}
