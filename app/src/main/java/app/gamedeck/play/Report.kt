package app.gamedeck.play

import android.content.ClipData
import android.content.ClipboardManager
import android.content.Context
import android.os.Build
import app.gamedeck.Games
import app.gamedeck.Phone
import java.io.File
import java.io.IOException

/** What a player sends when something does not work: enough to tell why without seeing the phone. */
object Report {
    // Short enough to be pasted whole into a chat, with what tells most first.
    private const val ERROR_LINES = 15
    private const val LOG_LINES = 50
    private const val LOGCAT_LINES = 20
    private const val STEAM_LINES = 8
    private const val FILES = 40
    private const val ENGINE_LINES = 30
    private const val TRANSLATOR_LINES = 15
    private const val LIMIT = 12_000
    private val TELLING = Regex("MESA|TU:|kgsl|[Vv]ulkan|Fatal signal|libc +:|GameDeck")
    private val ERRORS = Regex(":err:|^err: |^wine: |Unhandled|Assertion")

    /** Lines that every start has by the hundred. */
    private val NOISE = listOf(
        "init_physical_device", "vulkan_init_once", "vkGetInstanceProcAddr", "vkGetDeviceProcAddr",
        "lsteamclient disabled", "winebth",
    )

    /** Noted when the game's desktop starts, for a report made later or from the library. */
    fun started(context: Context, appId: Int, command: List<String>) {
        file(context).writeText("$appId\n${command.joinToString(" ")}")
    }

    fun copy(context: Context, title: String, note: String = "") {
        context.getSystemService(ClipboardManager::class.java)
            .setPrimaryClip(ClipData.newPlainText(title, text(context, title, note)))
    }

    private fun text(context: Context, title: String, note: String) = buildString {
        appendLine(title)
        appendLine("${Phone.chip}, Android API ${Build.VERSION.SDK_INT}")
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
        // Unity games keep their own account of how far they got, and why they stopped.
        val engine = File(context.filesDir, "wine/prefix/drive_c/users/steamuser/AppData/LocalLow")
            .walkTopDown().maxDepth(3).filter { it.name == "Player.log" }.maxByOrNull { it.lastModified() }
        section("Game's own log", engine?.let { file -> tail(file, ENGINE_LINES) { it.isNotBlank() } }.orEmpty())
        val translator = File(context.cacheDir, "wine/dxvk").listFiles().orEmpty().filter { it.extension == "log" }
        section(
            "Translator's logs",
            translator.sortedBy { it.name }.joinToString("\n") { file ->
                file.name + ":\n" + tail(file, TRANSLATOR_LINES) { it.isNotBlank() }
            },
        )
        section("Running", running())
        section("Android", android())
        section("Log", log?.let { tail(it, LOG_LINES, ::wanted) }.orEmpty())
        val steam = File(context.filesDir, "wine/prefix/drive_c/Program Files (x86)/Steam/logs")
        for (name in listOf("console_log.txt", "steamui_html.txt", "webhelper.txt", "bootstrap_log.txt")) {
            val file = File(steam, name)
            if (file.isFile) section("Steam $name", tail(file, STEAM_LINES) { it.isNotBlank() })
        }
        val appId = started.substringBefore('\n').toIntOrNull() ?: 0
        if (appId > 0) {
            // The names tell what a game is built with.
            val folder = Games.folder(context, appId)
            section("Files", folder.listFiles().orEmpty().sorted().take(FILES).map { "  ${it.name}${if (it.isDirectory) "/" else ""}" })
        }
    }.take(LIMIT)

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
        "  ${process.name} ${command.take(160)}\n    $summary"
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
