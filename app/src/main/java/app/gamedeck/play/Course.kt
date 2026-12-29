package app.gamedeck.play

import android.app.ActivityManager
import android.content.Context
import android.os.Debug
import app.gamedeck.Games
import app.gamedeck.Savings
import java.io.File
import java.io.IOException
import java.nio.file.Files

/**
 * How a run went from its start to its end, a line each time it is looked: what memory the game
 * takes and what is left, what it reads, how long its pages kept it waiting and which of its files it
 * has open. A game that stands at a loading screen, or that Android ends for want of memory, says
 * none of this itself. Looked only where detailed data is asked for.
 */
object Course {
    /** The beginning and the end say most: what is between them is thinned as a run gets long. */
    private const val MOST = 32
    private const val FIRST = 6
    private const val LAST = 14
    private const val FILES = 3
    private const val MAP_EVERY = 30L
    private const val TICKS = 100
    /** Sizes that are no part of what graphics memory is made of. */
    private val ELSEWHERE = setOf("taken", "saved", "disk")

    /** Programs that are beside every game. */
    private val BESIDE = setOf("explorer.exe", "services.exe", "winedevice.exe", "plugplay.exe", "rpcss.exe", "svchost.exe", "conhost.exe", "gamedeck-wait.exe", "steam.exe", "steamservice.exe", "steamwebhelper.exe")

    /** Counters of a program that only grow, of which what was added since the last look is told. */
    private class Seen(val pid: Int, val at: Long, val faults: Long, val read: Long, val disk: Long, val ticks: Long, val wrote: Long, val busy: Long)

    private var last: Seen? = null
    private var mapped = -MAP_EVERY
    private var asked = -MAP_EVERY

    private fun file(context: Context) = File(context.filesDir, "course")

    fun started(context: Context) {
        last = null
        mapped = -MAP_EVERY
        asked = -MAP_EVERY
        file(context).delete()
    }

    fun lines(context: Context): List<String> = file(context).written().lines().filter { it.isNotBlank() }

    fun sample(context: Context, seconds: Long, running: List<WineProgram>, appId: Int) {
        if (!Pace.detailed(context)) return
        val phone = ActivityManager.MemoryInfo()
        context.getSystemService(ActivityManager::class.java).getMemoryInfo(phone)
        val meminfo = read(File("/proc/meminfo"))
        var line = "  ${seconds}s: ${phone.availMem shr 20} MB free, swap ${(number(meminfo, "SwapTotal") - number(meminfo, "SwapFree")) shr 10} of ${number(meminfo, "SwapTotal") shr 10} MB taken"
        val programs = running.map { it to read(File("/proc/${it.pid}/status")) }
        // What the game is not: all the programs of Windows with it, their server, and this process of the app.
        line += "; all of Windows ${held(programs.map { it.second })} MB, wineserver ${held(listOfNotNull(server()))}"
        if (seconds - asked >= if (phone.availMem < phone.totalMem / 4) MAP_EVERY / 3 else MAP_EVERY) {
            asked = seconds
            line += "; app: ${own()}"
        }
        var way: Long? = null
        val game = programs.filter { it.first.name.lowercase() !in BESIDE }
            .maxByOrNull { (_, status) -> number(status, "VmRSS") + number(status, "VmSwap") }
        if (game != null) {
            val (program, status) = game
            val process = File("/proc/${program.pid}")
            // What the kernel counts for a process, after its name in brackets: the state comes first.
            val counted = read(File(process, "stat")).substringAfterLast(") ").split(' ')
            fun counter(at: Int) = counted.getOrNull(at)?.toLongOrNull() ?: 0L
            val io = read(File(process, "io"))
            val keeper = Savings.of(context, program.pid)
            fun kept(name: String) = keeper[name] ?: 0L
            way = keeper["way"]
            val now = Seen(program.pid, System.nanoTime() / 1_000_000, counter(9), number(io, "rchar"), number(io, "read_bytes"), counter(11) + counter(12), kept("wrote"), kept("busy"))
            val before = last?.takeIf { it.pid == program.pid }
            last = now
            line += "; ${program.name} ${number(status, "VmRSS") shr 10}+${number(status, "VmSwap") shr 10} MB, ${kept("disk") shr 10} on the disk, " +
                graphics(context, appId)
            // Going through all of a large program's memory holds it up, also when memory is short.
            if (seconds - mapped >= MAP_EVERY) {
                mapped = seconds
                line += "; of kinds: ${kinds(context, process, appId)}"
            }
            if (before != null) {
                val passed = maxOf(now.at - before.at, 1)
                line += "; since: read ${(now.read - before.read) shr 20} MB, ${(now.disk - before.disk) shr 20} from the disk, " +
                    "${now.faults - before.faults} pages waited for, cpu ${(now.ticks - before.ticks) * 1000 * 100 / TICKS / passed}%"
                // Said here as well as for a report: that one cannot ask a game that Android has ended.
                if (keeper.isNotEmpty()) {
                    line += "; keeper: ${(now.wrote - before.wrote) * 1000 / 1024 / passed} MB/s written, ${(now.busy - before.busy) * 100 / passed}% at the disk, " +
                        "${kept("wrote") shr 10} MB in all, ${kept("gap")} ms between writes${if (kept("crowded") == 1L) ", no room to compress" else ""}, " +
                        "${kept("partly") shr 10} MB partly compressed, read ${kept("read") shr 10} MB in large pieces, ${kept("alike") shr 10} of it in step with the file"
                    line += "; ${Savings.disk(keeper)}"
                    Savings.paced(keeper).let { if (it.isNotEmpty()) line += "; $it" }
                    Savings.taken(keeper).let { if (it.isNotEmpty()) line += "; $it" }
                }
            }
            val open = open(context, process, appId)
            if (open.isNotEmpty()) line += "; open: $open"
        }
        val all = (lines(context) + line).toMutableList()
        // What the kernel can do decides how memory is saved, so both stand at the very start.
        if (all.size == 1) all[0] += "; kernel ${System.getProperty("os.version")}"
        if (way != null && ", keeper way " !in all[0]) all[0] += ", keeper way $way"
        val kept = if (all.size <= MOST) all else {
            val between = all.subList(FIRST, all.size - LAST).filterIndexed { n, _ -> n % 2 == 0 }
            all.take(FIRST) + between + all.takeLast(LAST)
        }
        file(context).writeLasting(kept.joinToString("\n"))
    }

    /** What programs hold in memory and what of it is compressed, in megabytes, from what the kernel says of each. */
    private fun held(statuses: List<String>) =
        "${statuses.sumOf { number(it, "VmRSS") } shr 10}+${statuses.sumOf { number(it, "VmSwap") } shr 10}"

    /** What the kernel says of the server that all Windows programs talk to, which is none of them. */
    private fun server(): String? = File("/proc").listFiles().orEmpty()
        .filter { it.name.toIntOrNull() != null }
        .firstOrNull { process -> read(File(process, "cmdline")).split('\u0000').any { it.endsWith("/wineserver") || it == "wineserver" } }
        ?.let { read(File(it, "status")) }

    /** What this process, the game's of the app, takes, as Android counts it. */
    private fun own(): String {
        val memory = Debug.MemoryInfo()
        Debug.getMemoryInfo(memory)
        fun of(name: String) = (memory.getMemoryStat("summary.$name")?.toLongOrNull() ?: 0L) shr 10
        return "java ${of("java-heap")}, native ${of("native-heap")}, graphics ${of("graphics")}, " +
            "all ${of("total-pss")} MB, ${of("total-swap")} of that compressed"
    }

    /** What Deviant's own Direct3D holds, how that is made up, and how old these figures are. */
    private fun graphics(context: Context, appId: Int): String {
        val state = Savings.ofTextures(context, appId)
        val parts = state.filter { (name, size) -> name !in Savings.TEXTURE_COUNTS && name !in ELSEWHERE && size >= 1024 }
        val age = Savings.texturesAge(context, appId)?.let { " told $it s ago" }.orEmpty()
        return "graphics ${(state["taken"] ?: 0L) shr 10}$age (${parts.entries.joinToString { "${it.key} ${it.value shr 10}" }})"
    }

    /**
     * What a program's memory is, in megabytes in use or compressed: the graphics chip's, files of the
     * game or of programs, what was put on the disk, and memory without a name, by the size of its
     * stretches. A stretch of many megabytes is mostly what the game read in or made for itself.
     */
    private fun kinds(context: Context, process: File, appId: Int): String {
        val game = if (appId > 0) Games.folder(context, appId).path else null
        val sums = LinkedHashMap<String, Long>()
        var kind = ""
        try {
            File(process, "smaps").forEachLine { line ->
                val first = line.substringBefore(' ')
                if ('-' in first) {
                    val parts = line.split(' ', limit = 6)
                    val path = parts.getOrNull(5)?.trim().orEmpty()
                    val size = first.substringAfter('-').toULong(16) - first.substringBefore('-').toULong(16)
                    kind = when {
                        "kgsl" in path || "dma" in path -> "chip"
                        "/keep-" in path -> "kept"
                        game != null && game in path -> "game files"
                        path.endsWith(".dll", true) || path.endsWith(".exe", true) || path.endsWith(".so") -> "programs"
                        path.startsWith("/") && "(deleted)" !in path -> "other files"
                        size >= (64uL shl 20) -> "unnamed large"
                        size >= (1uL shl 20) -> "unnamed middle"
                        else -> "unnamed small"
                    }
                } else if (line.startsWith("Rss:") || line.startsWith("Swap:")) {
                    sums.merge(kind, line.filter(Char::isDigit).toLong(), Long::plus)
                }
            }
        } catch (e: IOException) {
            return "not told"
        }
        return sums.entries.sortedByDescending { it.value }.filter { it.value >= 1024 }.joinToString { "${it.key} ${it.value shr 10}" }
    }

    /** The largest of the game's own files that a program has open, and how far into them it is where that is told. */
    private fun open(context: Context, process: File, appId: Int): String {
        if (appId <= 0) return ""
        val folder = Games.folder(context, appId).canonicalPath + "/"
        val found = File(process, "fd").listFiles().orEmpty().mapNotNull { descriptor ->
            val target = try {
                Files.readSymbolicLink(descriptor.toPath()).toString()
            } catch (e: IOException) {
                return@mapNotNull null
            }
            if (!target.startsWith(folder) && !target.startsWith(Games.folder(context, appId).path + "/")) return@mapNotNull null
            val file = File(target)
            val size = file.length()
            val place = read(File(process, "fdinfo/${descriptor.name}")).lineSequence().firstOrNull { it.startsWith("pos:") }?.substringAfter(':')?.trim()?.toLongOrNull() ?: 0L
            Triple(file.name, size, place)
        }.distinctBy { it.first }
        val largest = found.sortedByDescending { it.second }.take(FILES)
            .joinToString { (name, size, place) -> "$name ${size shr 20} MB" + if (place > 0 && size > 0) " at ${place * 100 / size}%" else "" }
        return if (found.size > FILES) "$largest and ${found.size - FILES} more" else largest
    }

    private fun number(text: String, name: String) = text.lineSequence().firstOrNull { it.startsWith("$name:") }
        ?.filter(Char::isDigit)?.toLongOrNull() ?: 0L

    private fun read(file: File) = try {
        file.readText()
    } catch (e: IOException) {
        ""
    }
}
