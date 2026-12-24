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
    private const val LOG_LINES = 150
    private const val STEAM_LINES = 25
    private const val FILES = 60
    private const val LOGCAT_LINES = 50
    private val TELLING = Regex("MESA|TU:|kgsl|[Vv]ulkan|wine|Fatal signal|avc: +denied|libc +:|GameDeck")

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
        val appId = started.substringBefore('\n').toIntOrNull() ?: 0
        if (appId > 0) {
            // The names tell what a game is built with.
            val folder = Games.folder(context, appId)
            appendLine("Files:")
            folder.walkTopDown().maxDepth(2).drop(1).take(FILES)
                .forEach { appendLine("  ${it.relativeTo(folder).path}${if (it.isDirectory) "/" else " ${it.length()}"}") }
        }
        appendLine("Running:")
        running().forEach(::appendLine)
        appendLine("Android:")
        android().forEach(::appendLine)
        appendLine("Log:")
        val log = File(context.filesDir, "wine/wine.log")
        if (log.isFile) {
            // Windows' own libraries and two lines every start has would push out everything else.
            tail(log, LOG_LINES) {
                (": builtin" !in it || "vulkan" in it) && "lsteamclient disabled" !in it
            }.forEach(::appendLine)
        }
        val steam = File(context.filesDir, "wine/prefix/drive_c/Program Files (x86)/Steam/logs")
        for (name in listOf("bootstrap_log.txt", "steamui_html.txt", "webhelper.txt")) {
            val file = File(steam, name)
            if (!file.isFile) continue
            appendLine("Steam $name:")
            tail(file, STEAM_LINES) { true }.forEach(::appendLine)
        }
    }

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
            all.filter { line -> TELLING.containsMatchIn(line) }.toList().takeLast(LOGCAT_LINES).map { it.take(250) }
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
