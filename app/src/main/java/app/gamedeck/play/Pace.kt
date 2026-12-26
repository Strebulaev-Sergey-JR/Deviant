package app.gamedeck.play

import android.content.Context
import android.os.PowerManager
import android.os.SystemClock
import android.view.MotionEvent
import app.gamedeck.Wine
import java.io.File
import java.io.IOException

/**
 * What a game's frames are waiting for. Deviant's own Direct3D writes down every few seconds where
 * the time went, see native/d3d/src/meter.h, and the kernel tells how busy each thread was. Together
 * they say whether the processor or the graphics chip is too slow for the game, or something of ours.
 */
object Pace {
    private const val LINES = 48
    private const val WITHOUT_FRAMES = 15L
    private const val THREADS = 5
    private const val MEASURED = 2
    /** Two lines a time, and more than one time: the last may be a menu, while it is the game that is slow. */
    private const val DEAREST = 4
    /** What the kernel tells of a Qualcomm chip, where an app may read it. */
    private const val CHIP = "/sys/class/kgsl/kgsl-3d0"
    /** The kernel counts the time of threads in hundredths of a second. */
    private const val TICKS = 100
    private val STEAM = setOf("steam.exe", "steamwebhelper.exe", "explorer.exe", "services.exe")

    private class Thread(val name: String, val ticks: Long, val core: String)

    private var seen = 0L
    private var lookedAt = 0L
    private var before = emptyMap<String, Long>()

    private fun folder(context: Context) = File(context.filesDir, "pace")
    private fun lines(context: Context) = File(folder(context), "lines")
    private fun passes(context: Context) = File(folder(context), "passes")
    private fun draws(context: Context) = File(folder(context), "draws")

    fun variables(context: Context): Map<String, String> =
        mapOf("GAMEDECK_PACE" to Wine.windowsPath(folder(context).apply { mkdirs() }))

    fun started(context: Context) = folder(context).listFiles().orEmpty().forEach { it.delete() }

    private var touches = 0
    private var touchDelay = 0L
    private var longestTouch = 0L

    /** How long Android took to hand over a touch. */
    @Synchronized
    fun touched(event: MotionEvent) {
        val delay = SystemClock.uptimeMillis() - event.eventTime
        touches++
        touchDelay += delay
        longestTouch = maxOf(longestTouch, delay)
    }

    @Synchronized
    private fun touches(): String {
        if (touches == 0) return ""
        val said = ", touches came after ${touchDelay / touches} ms, at most $longestTouch"
        touches = 0
        touchDelay = 0
        longestTouch = 0
        return said
    }

    fun told(context: Context, count: Int): List<String> =
        read(lines(context)).lines().filter { it.isNotBlank() }.takeLast(count) +
            listOf(passes(context), draws(context)).flatMap { file -> read(file).lines().filter { it.isNotBlank() } }

    /** Called every few seconds while a game runs. */
    fun sample(context: Context, seconds: Long) {
        val state = folder(context).listFiles().orEmpty().filter { it.name.toIntOrNull() != null && it.lastModified() > seen }
            .map { it to read(it).trim().split(' ').chunked(2).filter { pair -> pair.size == 2 }.associate { (name, value) -> name to value } }
            .filter { (_, values) -> values["program"] !in STEAM }
            .maxByOrNull { (_, values) -> values["frames"]?.toLongOrNull() ?: 0L }
        // Another translator of graphics says nothing, and the threads are worth knowing all the same.
        val now = System.nanoTime() / 1_000_000
        if (state == null && now - lookedAt < WITHOUT_FRAMES * 1000) return
        val threads = threads(state?.second?.get("program"))
        val passed = now - lookedAt
        val busy = threads.mapNotNull { (id, thread) -> before[id]?.let { thread to (thread.ticks - it) * 1000 * 100 / TICKS / passed } }
            .filter { it.second > 0 }.sortedByDescending { it.second }.take(THREADS)
            .joinToString { (thread, share) -> "${thread.name} $share% on ${thread.core}" }
        before = threads.mapValues { it.value.ticks }
        lookedAt = now
        val frames = state?.let { (file, values) ->
            seen = file.lastModified()
            values["sampled"]?.let { keep(passes(context), "  ${seconds}s, one frame pass by pass: ${measured(it)}", MEASURED) }
            values["dearest"]?.let { keep(draws(context), "  ${seconds}s, ${dearest(it)}${outline(values["outline"])}", DEAREST) }
            frames(values)
        }
        if (frames == null && busy.isEmpty()) return
        val line = "  ${seconds}s: ${frames ?: "no word of frames"}\n    busy: $busy; ${speed()}${chip(state?.second.orEmpty())}${heat(context)}${written(state?.second.orEmpty())}${touches()}"
        keep(lines(context), line, LINES)
    }

    private fun keep(file: File, text: String, most: Int) =
        file.writeText((read(file).lines().filter { it.isNotBlank() } + text.lines()).takeLast(most).joinToString("\n"))

    private fun millis(micros: Long) = "%.1f".format(java.util.Locale.US, micros / 1000.0)

    /**
     * The passes as native/d3d/src/renderer.cpp tells them: size, colours, depth with a mark when it counted, draws, microseconds.
     * Behind the draws of a large pass of few stands what each does, and a picture that was made larger says why in the
     * place of the depth.
     */
    private fun measured(passes: String): String = passes.split(',').joinToString("; ") { pass ->
        val parts = pass.split(':')
        if (parts.size < 5) return@joinToString "outside of them ${millis(parts.last().toLongOrNull() ?: 0L)} ms"
        val (size, colours, depth, draws, time) = parts
        val count = draws.substringBefore('{')
        val does = draws.substringAfter('{', "").removeSuffix("}").let { if (it.isEmpty()) "" else " (${it.replace("/", ", ")})" }
        val what = if (colours == "larger") "larger as it is $depth" else {
            val used = if (depth.endsWith("!") || depth == "none") "" else " unused"
            "$colours, depth ${depth.trimEnd('!')}$used"
        }
        "$size $what, $count draws$does ${millis(time.toLongOrNull() ?: 0L)}"
    }

    /** The draws that took most in the two passes that did, as the renderer tells them. */
    private fun dearest(passes: String): String =
        "the dearest draws, each with corners, pixels, instructions + looks at textures for a pixel, blending, depth, largest texture, shaders: " +
            passes.split(';').joinToString("; ") { pass ->
                val draws = pass.split(',').map { it.split(':') }
                "${draws[0][0]}, ${draws[0].getOrNull(1)} draws: " + draws.drop(1).filter { it.size >= 9 }.joinToString { draw ->
                    "#${draw[0]} ${draw[1]} ${draw[2]} ${draw[3]}+${draw[4]} ${draw.drop(5).joinToString(" ")}"
                }
            }

    /** What the dearest draw of all does, as native/d3d/src/cost.h and Renderer::foundNow tell it. */
    private fun outline(text: String?): String {
        val (shader, kinds, looks, numbers, textures) = text?.split('|')?.takeIf { it.size == 5 } ?: return ""
        val (all, nothing, one, unknown) = numbers.split('+').takeIf { it.size == 4 } ?: return ""
        fun list(items: String) = items.split('+').joinToString(" ").ifEmpty { "none" }
        return "\n    the dearest of them, $shader: ${list(kinds)}; looks, each with what its place is made of: ${list(looks)}; " +
            "$all numbers, $nothing of them 0, $one of them 1, $unknown unknown; textures: ${list(textures)}"
    }

    /** The longest frames, each with what was waited for in it. */
    private fun worst(values: Map<String, String>): String {
        val frames = values["worst"]?.split(',').orEmpty().map { it.split(':') }
        if (frames.isEmpty()) return ""
        return ". The longest: " + frames.joinToString { frame ->
            val waits = frame.drop(1).joinToString { part ->
                val name = part.substringBefore('=')
                val value = part.substringAfter('=').toLongOrNull() ?: 0L
                if (name == "pipelines") "$value new pipelines" else "$name ${millis(value)}"
            }
            millis(frame[0].toLongOrNull() ?: 0L) + if (waits.isEmpty()) "" else " ($waits)"
        }
    }

    /** The frame that took the chip longest, with what was in it. */
    private fun hardest(values: Map<String, String>): String {
        val (time, draws, passes, speed) = values["hardest"]?.split(':')?.takeIf { it.size == 4 } ?: return ""
        return ". The chip's hardest: ${millis(time.toLongOrNull() ?: 0L)} ms for $draws draws in $passes passes at $speed% of its speed"
    }

    /** When the size of scenes last changed, and why, as native/d3d/src/level.h has it. */
    private fun sized(values: Map<String, String>): String {
        val (step, why, seconds) = values["sized"]?.split(':')?.takeIf { it.size == 3 } ?: return ""
        val reason = when (why) {
            "late" -> "frames were late"
            "unreachable" -> "more frames cannot be had at any size"
            "quicker" -> "more frames seem possible"
            "others" -> "frames wait for something else"
            "room" -> "the chip has time over"
            "best" -> "it brings most frames"
            "useless" -> "smaller brought nothing"
            "limit" -> "text is part of them"
            else -> "there was no scene"
        }
        return " (from ${step.replace(">", " to ")}% $seconds s before, as $reason)"
    }

    private fun frames(values: Map<String, String>): String? {
        fun number(name: String) = values[name]?.toLongOrNull() ?: 0L
        val count = number("frames").takeIf { it > 0 } ?: return null
        val time = number("time")
        fun each(micros: Long) = "%.1f".format(java.util.Locale.US, maxOf(micros, 0L) / 1000.0 / count)
        val game = time - number("behind") - number("held") - number("asked") - number("paced")
        val ours = time - number("idle") - number("screen") - number("chip") - number("made")
        val together = if (number("together") > 0) ", no smaller as text cannot be told from them" else ""
        val enough = if (number("aim") > 1) ", to be in time for ${number("rate") / number("aim")} a second" else ""
        val scene = number("scene").let { if (it in 1..99) " with scenes drawn at $it% of each side$together$enough" else "" } + sized(values)
        val cuts = listOf("wished" to "by the game's wish", "questions" to "for what it asked", "roomless" to "for want of a picture of the screen")
            .filter { number(it.first) * 20 >= count }
            .joinToString { "%.1f ".format(java.util.Locale.US, number(it.first).toDouble() / count) + it.second }
            .let { if (it.isEmpty()) "" else " ($it)" }
        // Those that were only just needed again, and are blurred until all of them is there.
        val partly = number("partly").let { if (it == 0L) "" else ", $it textures drawn before they were whole, for up to ${number("partlyFor")} ms" }
        return "${count * 1_000_000 / maxOf(time, 1)} frames a second, longest ${number("longest") / 1000} ms, ${number("slow")} of $count over 50. " +
            "Each: game ${each(game)} ms (waits ${each(number("behind"))}, held back ${each(number("held"))}, for data ${each(number("asked"))}, by its wish ${each(number("paced"))}), " +
            "our thread ${each(ours)} (waits for the screen ${each(number("screen"))}, for the chip ${each(number("chip"))}, makes pipelines ${each(number("made"))}), chip ${each(number("drawn"))}. Seen after ${each(number("answer"))}. " +
            "${values["width"]}x${values["height"]}$scene on a screen of ${number("rate")} a second, ${number("draws") / count} draws, ${number("shorter") / count} of them with shorter shaders, and ${number("vain") / count} left out$partly, ${number("passes") / count} passes, " +
            "${number("dispatches") / count} computations, ${number("submissions") / count} submissions$cuts, ${number("pipelines")} new pipelines${worst(values)}${hardest(values)}"
    }

    /** The threads of the game: of [program], or else of the program that holds most memory. */
    private fun threads(program: String?): Map<String, Thread> {
        val process = File("/proc").listFiles().orEmpty().filter { it.name.toIntOrNull() != null }.mapNotNull { process ->
            val name = read(File(process, "cmdline")).split('\u0000').firstOrNull { it.endsWith(".exe", ignoreCase = true) }
                ?.substringAfterLast('\\')?.substringAfterLast('/')?.replace(' ', '_') ?: return@mapNotNull null
            if (program?.equals(name, ignoreCase = true) == false || name.lowercase() in STEAM) return@mapNotNull null
            process to (read(File(process, "statm")).split(' ').getOrNull(1)?.toLongOrNull() ?: 0L)
        }.maxByOrNull { it.second }?.first ?: return emptyMap()
        return File(process, "task").listFiles().orEmpty().mapNotNull { task ->
            val stat = read(File(task, "stat"))
            // The name is in brackets and may hold anything; what follows is counted from its end.
            val rest = stat.substringAfterLast(") ").split(' ')
            if (rest.size < 37) return@mapNotNull null
            val name = stat.substringAfter('(').substringBeforeLast(')')
            "${process.name}/${task.name}" to Thread(name, (rest[11].toLongOrNull() ?: 0L) + (rest[12].toLongOrNull() ?: 0L), rest[36])
        }.toMap()
    }

    /** Whether the fast cores are allowed to run as fast as they can. */
    private fun speed(): String {
        val cores = File("/sys/devices/system/cpu").listFiles().orEmpty().filter { it.name.matches(Regex("cpu\\d+")) }
        val fastest = cores.mapNotNull { core ->
            fun of(name: String) = read(File(core, "cpufreq/$name")).trim().toLongOrNull()
            of("scaling_cur_freq")?.let { now -> of("cpuinfo_max_freq")?.let { most -> now to most } }
        }.groupBy { it.second }.maxByOrNull { it.key }?.value?.maxByOrNull { it.first } ?: return "speed unknown"
        return "${fastest.first / 1000} of ${fastest.second / 1000} MHz"
    }

    /** How fast the graphics chip runs just now. Where the phone does not let an app know it is measured, see native/d3d/src/clock.h. */
    private fun chip(values: Map<String, String>): String {
        val now = read(File(CHIP, "gpuclk")).trim().toLongOrNull() ?: run {
            val speed = values["speed"]?.toLongOrNull() ?: 0L
            val clock = values["clock"]?.toLongOrNull() ?: 0L
            return if (speed == 0L) "" else ", chip ${if (clock > 0) "about $clock MHz, " else ""}$speed% of the fastest it ran"
        }
        val most = read(File(CHIP, "max_gpuclk")).trim().toLongOrNull()?.let { " of ${it / 1_000_000}" }.orEmpty()
        val busy = read(File(CHIP, "gpu_busy_percentage")).filter { it.isDigit() }.let { if (it.isEmpty()) "" else ", busy $it%" }
        return ", chip ${now / 1_000_000}$most MHz$busy"
    }

    /** Whether the phone's storage is slow at times. The game itself does not wait for this. */
    private fun written(values: Map<String, String>): String =
        values["written"]?.toLongOrNull()?.takeIf { it > 0 }?.let { ", writing these figures took ${millis(it)} ms at most" }.orEmpty()

    private fun heat(context: Context) = ", heat ${context.getSystemService(PowerManager::class.java).currentThermalStatus}"

    private fun read(file: File) = try {
        file.readText()
    } catch (e: IOException) {
        ""
    }
}
