package app.gamedeck.play

import android.content.Context
import app.gamedeck.Measure
import app.gamedeck.Sampler
import java.io.File
import java.io.IOException
import java.util.Locale
import java.util.zip.GZIPOutputStream

/**
 * What was measured, for a report: the main of it in a few lines, and all of it as a file of its own,
 * see [Sampler] for what the lines of it say.
 */
object Measured {
    private const val STEPS = 16
    private const val SLOW = 6
    private const val THREADS = 8
    private const val LOG_END = 1024 * 1024L
    private const val CHUNK = 500
    private val NAMES = listOf("game", "download")

    /** From the screen of the last game on: what happened and how long after. */
    fun launch(context: Context): List<String> {
        val events = lines(Measure.events(context)).map { it.split('\t') }.filter { it.size == 4 }
        val from = events.indexOfLast { it[3] == "game: screen opened" }
        if (from < 0) return emptyList()
        val start = events[from][0].toLongOrNull() ?: return emptyList()
        return events.drop(from).filter { it[2] == "game" }.take(STEPS)
            .map { "  +${seconds((it[0].toLongOrNull() ?: start) - start)} ${it[3]}" }
    }

    /** How long the app's own screens took to show, and their last late frames. */
    fun app(context: Context): List<String> {
        val events = lines(Measure.events(context)).map { it.split('\t') }.filter { it.size == 4 && it[2] == "app" }
        val shown = events.filter { "slow frame" !in it[3] }.takeLast(SLOW)
        val slow = events.filter { "slow frame" in it[3] }.takeLast(SLOW)
        return (shown + slow).map { "  ${seconds(it[1].toLongOrNull() ?: 0L)} after its process: ${it[3]}" }
    }

    /** The whole run in figures: the frames, the threads that had most to do and how long they stood in line for a core. */
    fun whole(context: Context): List<String> {
        val file = Sampler.file(context, "game")
        if (!file.isFile) return emptyList()
        val frames = ArrayList<Long>()
        val threads = HashMap<String, DoubleArray>()
        val programs = HashMap<String, String>()
        val cores = ArrayList<DoubleArray>()
        var seconds = 0L
        var least = Long.MAX_VALUE
        var hottest = 0
        var major = 0L
        try {
            file.useLines { all ->
                for (line in all) {
                    val f = line.split('\t')
                    if (f.size < 3 || f[0] == "H") continue
                    seconds = f[1].toLongOrNull()?.div(1000) ?: seconds
                    when (f[0]) {
                        "F" -> f[2].split(',').mapNotNullTo(frames) { it.toLongOrNull()?.takeIf { apart -> apart < PAUSE } }
                        "C" -> f[2].split(',').forEachIndexed { core, mhz ->
                            while (cores.size <= core) cores += DoubleArray(2)
                            cores[core][0] += mhz.toDoubleOrNull() ?: 0.0
                            cores[core][1] += 1.0
                        }
                        "R" -> least = minOf(least, f[2].toLongOrNull() ?: least)
                        "T" -> hottest = maxOf(hottest, f[2].toIntOrNull() ?: 0)
                        "P" -> if (f.size > 3) programs[f[2]] = f[3]
                        "U" -> if (f.size > 11) {
                            val sum = threads.getOrPut("${programs[f[2]] ?: f[2]}/${f[4]}") { DoubleArray(2) }
                            sum[0] += f[7].toDoubleOrNull() ?: 0.0
                            sum[1] += f[8].toDoubleOrNull() ?: 0.0
                            major += f[11].toLongOrNull() ?: 0L
                        }
                    }
                }
            }
        } catch (e: IOException) {
            return emptyList()
        }
        val said = ArrayList<String>()
        if (frames.isNotEmpty()) {
            frames.sort()
            fun at(part: Double) = frames[((frames.size - 1) * part).toInt()] / 10.0
            fun over(tenths: Long) = frames.count { it > tenths } * 100.0 / frames.size
            val slowest = frames.takeLast(maxOf(frames.size / 100, 1)).average()
            said += "  ${frames.size} frames: half within ${at(0.5)} ms, 95% within ${at(0.95)}, 99% within ${at(0.99)}, longest ${at(1.0)}; " +
                "slowest 1% are ${number(10_000.0 / maxOf(slowest, 1.0))} fps; over 17 ms ${number(over(170))}%, over 34 ms ${number(over(340))}%"
        }
        said += "  $seconds s, cores MHz on average ${cores.joinToString(" ") { number(it[0] / maxOf(it[1], 1.0)) }}, " +
            "least memory free ${if (least == Long.MAX_VALUE) "?" else "${least / 1024}"} MB, thermal $hottest, $major pages read back"
        val span = maxOf(seconds, 1L) * 10.0
        said += threads.entries.sortedByDescending { it.value[0] }.take(THREADS)
            .map { "  ${it.key}: ${number(it.value[0] / span)}% of a core, waited for one ${number(it.value[1] / span)}%" }
        return said
    }

    /**
     * All that was measured, the end of Wine's log with it, packed into [to]. [clean] takes out what says
     * who the player is. False where there is nothing that was measured.
     */
    fun pack(context: Context, to: File, clean: (String) -> String): Boolean {
        val lost = ChipLost.file(context)
        val detailed = Pace.detailed(context)
        if (!detailed && !lost.isFile) return false
        val files = listOf(Measure.events(context), lost, File(context.filesDir, "course")) +
            // Without detailed data, those there are of an earlier run.
            (if (detailed) NAMES else emptyList()).flatMap { listOf(Sampler.file(context, it).path + ".old", Sampler.file(context, it).path) }.map(::File)
        if (files.none { it.isFile }) return false
        return try {
            to.parentFile?.mkdirs()
            GZIPOutputStream(to.outputStream()).bufferedWriter().use { out ->
                fun put(name: String, lines: Sequence<String>) {
                    out.write("==== $name\n")
                    for (some in lines.chunked(CHUNK)) out.write(clean(some.joinToString("\n", postfix = "\n")))
                }
                for (file in files.filter { it.isFile }) file.useLines { put(file.name, it) }
                val log = File(context.filesDir, "wine/wine.log")
                if (log.isFile) {
                    log.inputStream().use { from ->
                        from.skip(maxOf(log.length() - LOG_END, 0L))
                        put("wine.log", from.bufferedReader().lineSequence())
                    }
                }
            }
            true
        } catch (e: IOException) {
            false
        }
    }

    /** Frames further apart than this, in tenths of a millisecond, are a game that was stopped or loading. */
    private const val PAUSE = 10_000L

    private fun number(value: Double) = "%.0f".format(Locale.US, value)

    private fun seconds(millis: Long) = "%.1f s".format(Locale.US, millis / 1000.0)

    private fun lines(file: File) = try {
        file.readLines()
    } catch (e: IOException) {
        emptyList()
    }
}
