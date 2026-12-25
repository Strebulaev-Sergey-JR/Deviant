package app.gamedeck.play

import android.app.ActivityManager
import android.content.ClipData
import android.content.ClipboardManager
import android.content.Context
import android.os.Build
import app.gamedeck.Games
import app.gamedeck.Phone
import java.io.File
import java.io.IOException
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale

/** What a player sends when something does not work: enough to tell why without seeing the phone. */
object Report {
    // Short enough to be pasted whole into a chat, with what tells most first.
    private const val ERROR_LINES = 15
    private const val CRASH_LINES = 32
    private const val OWN_LINES = 12
    private const val LOG_LINES = 50
    private const val LOGCAT_LINES = 20
    private const val STEAM_LINES = 20
    private const val FILES = 40
    private const val ENGINE_LINES = 30
    private const val TRANSLATOR_LINES = 8
    private const val LIMIT = 12_000
    private const val SAMPLES = 12
    private const val EXITS = 2
    private val SIGN_INS = Regex("eyJ[A-Za-z0-9_-]+\\.[A-Za-z0-9_.-]+")
    private val TELLING = Regex("MESA|TU:|kgsl|[Vv]ulkan|Fatal signal|libc +:|GameDeck|Deviant")
    private val ERRORS = Regex(":err:|^err: |^wine: |Unhandled|Assertion")

    /** Lines that every start has by the hundred. */
    private val NOISE = listOf(
        "init_physical_device", "vulkan_init_once", "vkGetInstanceProcAddr", "vkGetDeviceProcAddr",
        "lsteamclient disabled", "winebth",
    )

    /** Noted when the game's desktop starts, for a report made later or from the library. */
    fun started(context: Context, appId: Int, command: List<String>, settings: GameSettings) {
        val direct3d = if (settings.direct3d == Direct3D.OWN) "Deviant's own Direct3D" else "DXVK"
        val translator = if (settings.translator == Translator.OWN) "Deviant's own translator" else "FEX"
        // What the player typed stays with the player.
        val chosen = settings.copy(program = null, arguments = "").toString()
        file(context).writeText("$appId\n${command.joinToString(" ")}\nWith: $direct3d, $translator\n$chosen")
        samples(context).delete()
    }

    private fun samples(context: Context) = File(context.filesDir, "memory")

    /**
     * Notes what memory is free and what the Windows programs hold. When Android ends a game for
     * want of memory, nothing else says so, and it can only be seen beforehand.
     */
    fun sample(context: Context, seconds: Long) {
        val memory = ActivityManager.MemoryInfo()
        context.getSystemService(ActivityManager::class.java).getMemoryInfo(memory)
        val programs = File("/proc").listFiles().orEmpty().mapNotNull { process ->
            val name = read(File(process, "cmdline")).split('\u0000').firstOrNull { it.endsWith(".exe", ignoreCase = true) }
                ?: return@mapNotNull null
            // What was moved out to compressed memory is still held.
            val kilobytes = read(File(process, "status")).lineSequence()
                .filter { it.startsWith("VmRSS:") || it.startsWith("VmSwap:") }
                .sumOf { it.filter(Char::isDigit).toLongOrNull() ?: 0L }
            name.substringAfterLast('\\').substringAfterLast('/') to kilobytes
        }
        val held = programs.sumOf { it.second }
        val largest = programs.sortedByDescending { it.second }.take(4)
            .joinToString { "${it.first} ${it.second shr 10}" }
        val line = "  ${seconds}s: ${memory.availMem shr 20} MB free of ${memory.totalMem shr 20}, " +
            "Windows programs hold ${held shr 10} MB ($largest)"
        val file = samples(context)
        val before = if (file.isFile) file.readLines() else emptyList()
        file.writeText((before + line).takeLast(SAMPLES).joinToString("\n"))
    }

    /** Why Android says this app's game processes ended, newest first. */
    private fun exits(context: Context): List<String> {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.R) return emptyList()
        return context.getSystemService(ActivityManager::class.java)
            .getHistoricalProcessExitReasons(null, 0, 16)
            .filter { it.processName.endsWith(":game") }
            .take(EXITS)
            .map { exit ->
                val time = SimpleDateFormat("HH:mm:ss", Locale.US).format(Date(exit.timestamp))
                "  $time reason ${exit.reason}, status ${exit.status}, ${exit.rss shr 10} MB, ${exit.description.orEmpty()}"
            }
    }

    fun copy(context: Context, title: String, note: String = "") {
        context.getSystemService(ClipboardManager::class.java)
            .setPrimaryClip(ClipData.newPlainText(title, text(context, title, note)))
    }

    private fun text(context: Context, title: String, note: String) = buildString {
        appendLine(title)
        val version = context.packageManager.getPackageInfo(context.packageName, 0).versionName
        appendLine("Deviant $version, ${Phone.chip}, Android API ${Build.VERSION.SDK_INT}")
        if (note.isNotEmpty()) appendLine(note)
        val started = file(context).takeIf { it.isFile }?.readText().orEmpty()
        appendLine("Started: ${started.substringAfter('\n')}")
        val log = File(context.filesDir, "wine/wine.log").takeIf { it.isFile }
        fun section(name: String, lines: List<String>) {
            if (lines.isEmpty()) return
            appendLine("$name:")
            lines.forEach(::appendLine)
        }
        section("Errors", log?.let { file -> tail(file, ERROR_LINES) { ERRORS.containsMatchIn(it) && wanted(it) } }.orEmpty())
        section("Crash", log?.let(::crash).orEmpty())
        // What Deviant's own parts have to say, first of all what they cannot do.
        section("Own parts", log?.let { file -> tail(file, OWN_LINES) { it.startsWith("gamedeck: ") && "put to rest" !in it } }.orEmpty())
        val appId = started.substringBefore('\n').toIntOrNull() ?: 0
        section("Memory", samples(context).takeIf { it.isFile }?.readLines().orEmpty().takeLast(8))
        section("Running", running())
        section("Steam for this game", steamState(context, appId))
        section("Ended", exits(context))
        // Unity games keep their own account of how far they got, and why they stopped.
        val engine = File(context.filesDir, "wine/prefix/drive_c/users/steamuser/AppData/LocalLow")
            .walkTopDown().maxDepth(3).filter { it.name == "Player.log" }.maxByOrNull { it.lastModified() }
        section("Game's own log", engine?.let { file -> tail(file, ENGINE_LINES) { it.isNotBlank() } }.orEmpty())
        val translator = File(context.cacheDir, "wine/dxvk").listFiles().orEmpty().filter { it.extension == "log" }
        section(
            "Translator's logs",
            translator.sortedBy { it.name }.flatMap { file ->
                listOf(file.name + ":") + tail(file, TRANSLATOR_LINES) { it.isNotBlank() }
            },
        )
        fun steamLogs() {
            val steam = File(context.filesDir, "wine/prefix/drive_c/Program Files (x86)/Steam/logs")
            for (name in listOf("console_log.txt", "steamui_html.txt", "webhelper.txt", "bootstrap_log.txt")) {
                val file = File(steam, name)
                if (file.isFile) section("Steam $name", tail(file, STEAM_LINES) { it.isNotBlank() })
            }
        }
        // A run through Steam is about Steam: what it says must not be what the limit cuts off.
        val throughSteam = "gamedeck-wait.exe" in started || "steam.exe" in started
        if (throughSteam) steamLogs()
        section("Android", android())
        section("Log", log?.let { tail(it, LOG_LINES, ::wanted) }.orEmpty())
        if (appId > 0) {
            // The names tell what a game is built with.
            val folder = Games.folder(context, appId)
            section("Files", folder.listFiles().orEmpty().sorted().take(FILES).map { "  ${it.name}${if (it.isDirectory) "/" else ""}" })
        }
    // A report is sent to others: no sign-in may be in it, whatever printed one.
    }.replace(SIGN_INS, "<sign-in>").take(LIMIT)

    /** Whether the game ran with a signed-in client, and what both sides said of each other. */
    private fun steamState(context: Context, appId: Int): List<String> {
        val prefix = File(context.filesDir, "wine/prefix/drive_c")
        val state = read(File(prefix, "gamedeck-steam.txt")).trim()
        val connection = File(prefix, "Program Files (x86)/Steam/logs/connection_log.txt")
        val logon = if (!connection.isFile) {
            emptyList()
        } else {
            tail(connection, 8) { "Log" in it || "U:1:" in it }.map { it.take(160) }
        }
        val game = File(prefix, "users/steamuser/AppData/LocalLow").walkTopDown().maxDepth(3)
            .filter { it.name == "Player.log" && appId > 0 }.maxByOrNull { it.lastModified() }
        val said = game?.let { log -> tail(log, 10) { "steam" in it.lowercase() && ":" in it && "(" !in it } }.orEmpty()
        return listOf("  script: ${state.ifEmpty { "nothing yet" }}") + logon + said.map { "  game: ${it.trim().take(200)}" }
    }

    /** Windows' own libraries say little, except the ones for graphics. */
    private fun wanted(line: String) = (": builtin" !in line || "vulkan" in line) && NOISE.none { it in line }

    /** The Windows programs alive now, and what each of their threads is waiting in. */
    private fun running(): List<String> = File("/proc").listFiles().orEmpty().mapNotNull { process ->
        val command = read(File(process, "cmdline")).replace('\u0000', ' ').trim()
        if (".exe" !in command) return@mapNotNull null
        val threads = File(process, "task").listFiles().orEmpty().map { thread ->
            // The state is the first letter after the thread's name, which is in brackets.
            val state = read(File(thread, "stat")).substringAfterLast(") ").take(1)
            "$state:${read(File(thread, "wchan")).trim()}"
        }
        val summary = threads.groupingBy { it }.eachCount().entries.joinToString(" ") { "${it.key}x${it.value}" }
        val held = read(File(process, "status")).lineSequence().firstOrNull { it.startsWith("VmRSS:") }
            ?.filter(Char::isDigit)?.toLongOrNull() ?: 0L
        "  ${process.name} ${held shr 10} MB ${command.take(160)}\n    $summary"
    }

    /** What the system logged about this app: the graphics driver speaks here, and so do crashes. */
    private fun android(): List<String> = try {
        val logcat = Runtime.getRuntime().exec(arrayOf("logcat", "-d", "-v", "brief", "-t", "3000"))
        logcat.inputStream.bufferedReader().useLines { all ->
            all.filter { line -> !line.startsWith("V/") && "avc:" !in line && TELLING.containsMatchIn(line) }.toList().takeLast(LOGCAT_LINES).map { it.take(250) }
        }
    } catch (e: IOException) {
        listOf(e.toString())
    }

    /** Where the first crash happened: the registers and the calls that led there, as Wine's debugger tells them. */
    private fun crash(log: File): List<String> = log.useLines { all ->
        all.dropWhile { !it.startsWith("Unhandled exception:") }.drop(1)
            .takeWhile { !it.startsWith("Modules:") && !it.startsWith("Threads:") }
            .filter { it.isNotBlank() && !ERRORS.containsMatchIn(it) }.take(CRASH_LINES).map { it.take(160) }.toList()
    }

    private fun read(file: File) = try {
        file.readText()
    } catch (e: IOException) {
        ""
    }

    private fun tail(file: File, count: Int, wanted: (String) -> Boolean): List<String> {
        val lines = ArrayDeque<String>()
        file.useLines { all ->
            for (line in all) {
                if (!wanted(line)) continue
                if (lines.size == count) lines.removeFirst()
                lines.addLast(line.take(300))
            }
        }
        return lines
    }

    private fun file(context: Context) = File(context.filesDir, "last-command")
}
