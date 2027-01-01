package app.gamedeck.play

import android.content.Context
import app.gamedeck.Games
import org.json.JSONArray
import org.json.JSONObject
import java.io.File

/** One way Steam itself starts a game, as its developer listed it. [program] uses forward slashes. */
data class LaunchOption(
    val program: String,
    val arguments: String,
    val folder: String,
    val type: String,
    val system: String,
    val architecture: String,
    val beta: String,
    val description: String,
)

/** Which program of a downloaded game to start. */
object Programs {
    private fun file(context: Context, appId: Int) = File(context.filesDir, "games/$appId.launch.json")

    fun save(context: Context, appId: Int, options: List<LaunchOption>) {
        val array = JSONArray(
            options.map {
                JSONObject()
                    .put("program", it.program).put("arguments", it.arguments).put("folder", it.folder)
                    .put("type", it.type).put("system", it.system).put("architecture", it.architecture)
                    .put("beta", it.beta).put("description", it.description)
            },
        )
        val file = file(context, appId)
        file.parentFile?.mkdirs()
        file.writeText(array.toString())
    }

    private fun options(context: Context, appId: Int): List<LaunchOption> = try {
        val array = JSONArray(file(context, appId).readText())
        (0 until array.length()).map { array.getJSONObject(it) }.map {
            LaunchOption(
                it.getString("program"), it.optString("arguments"), it.optString("folder"), it.optString("type"),
                it.optString("system"), it.optString("architecture"), it.optString("beta"), it.optString("description"),
            )
        }
    } catch (e: Exception) {
        emptyList()
    }

    /** The file at [path] under [root], however the case of its letters differs, or null. */
    fun resolve(root: File, path: String): File? {
        var at = root
        for (part in path.replace('\\', '/').split('/')) {
            if (part.isEmpty() || part == ".") continue
            if (part == "..") return null
            val exact = File(at, part)
            at = if (exact.exists()) exact else at.listFiles()?.firstOrNull { it.name.equals(part, ignoreCase = true) } ?: return null
        }
        return at
    }

    class Start(val program: File, val arguments: String, val folder: File)

    /** What the settings say, else what Steam would start on Windows, else the likeliest program. */
    fun choose(context: Context, appId: Int, settings: GameSettings, offline: Boolean = false): Start? {
        val root = Games.folder(context, appId)
        if (offline) offline(context, appId)?.let { option ->
            val program = resolve(root, option.program) ?: return@let
            val folder = resolve(root, option.folder)?.takeIf { it.isDirectory && option.folder.isNotEmpty() }
            return Start(program, option.arguments, folder ?: program.parentFile ?: root)
        }
        val listed = options(context, appId)
            .filter { it.system.isEmpty() || "windows" in it.system }
            .filter { it.beta.isEmpty() }
            // 64-bit first, then the ordinary way of starting over the special ones.
            .sortedBy { (if (it.architecture == "32") 2 else 0) + (if (it.type in ORDINARY) 0 else 1) }
        fun start(option: LaunchOption): Start? {
            val program = resolve(root, option.program)?.takeIf { it.isFile } ?: return null
            val folder = resolve(root, option.folder)?.takeIf { it.isDirectory && option.folder.isNotEmpty() }
            return Start(program, option.arguments, folder ?: program.parentFile ?: root)
        }
        settings.program?.let { chosen ->
            val program = resolve(root, chosen)?.takeIf { it.isFile }
            if (program != null) {
                val option = listed.firstOrNull { resolve(root, it.program) == program }
                return Start(program, settings.arguments.ifEmpty { option?.arguments.orEmpty() }, program.parentFile ?: root)
            }
        }
        // A launcher whose window cannot be shown is passed over for the game itself, where there is one.
        val start = listed.firstNotNullOfOrNull { option -> start(option)?.takeUnless { blank(it.program) } }
            ?: listed.firstNotNullOfOrNull(::start)?.let { launcher ->
                val other = if (!blank(launcher.program)) null else Facts.of(context, appId).programs
                    .firstOrNull { "launch" !in it.substringAfterLast('/').lowercase() }
                    ?.let { File(root, it) }?.let { Start(it, "", it.parentFile ?: root) }
                other ?: launcher
            }
            ?: Facts.of(context, appId).programs.map { File(root, it) }.let { all -> all.firstOrNull { !blank(it) } ?: all.firstOrNull() }
                ?.let { Start(it, "", it.parentFile ?: root) }
            ?: return null
        return if (settings.arguments.isEmpty()) start else Start(start.program, settings.arguments, start.folder)
    }

    /**
     * Whether a program is a launcher whose window would stay empty or not open: one made with .NET or
     * out of web pages, and neither of these is here.
     */
    private fun blank(program: File): Boolean {
        if ("launch" !in program.name.lowercase()) return false
        val beside = program.parentFile?.list().orEmpty().mapTo(HashSet()) { it.lowercase() }
        return WEB.any { it in beside } || File(program.parentFile, "resources/app.asar").isFile || Pe.of(program)?.managed == true
    }

    private val WEB = listOf("libcef.dll", "webview2loader.dll", "nw.dll")

    /** A way of starting that the developer lists for playing without the net and its anti-cheat, or null. */
    fun offline(context: Context, appId: Int): LaunchOption? {
        val root = Games.folder(context, appId)
        return options(context, appId).firstOrNull {
            (it.system.isEmpty() || "windows" in it.system) && it.beta.isEmpty() &&
                OFFLINE.containsMatchIn("${it.arguments} ${it.description}") && resolve(root, it.program)?.isFile == true
        }
    }

    private val OFFLINE = Regex(
        """no-?eac|no-?easyanticheat|no-?battl?eye|without (easy )?anti-?cheat|without (eac|battleye)|anti-?cheat (disabled|off)|offline""",
        RegexOption.IGNORE_CASE,
    )

    /** Whether a file of a game, by its path in it, could be the game. */
    fun likely(path: String): Boolean =
        path.endsWith(".exe", ignoreCase = true) && path.count { it == '/' } < 5 && HELPERS.none { it in path.lowercase() }

    /**
     * Whether a file, by its path in a game, is of an engine whose threads hand work to one another
     * through memory without asking for its order, as a PC's processor keeps it anyway. Unity does that
     * with every command of its drawing; the others have such threads or compile code as they run.
     */
    fun needsOrder(path: String): Boolean {
        val name = path.substringAfterLast('/')
        val lower = name.lowercase()
        return lower in THREADED || UNREAL.containsMatchIn(lower) || lower.endsWith(".pck") ||
            "engine/binaries/" in path.lowercase() ||
            // Older ones have it all in the program itself, but always this folder beside it.
            name in UNITY_FILES && path.substringBeforeLast('/', "").endsWith("_Data")
    }

    private val UNITY_FILES = setOf("globalgamemanagers", "data.unity3d", "mainData")
    /** Unity, Source, CryEngine, Java, .NET, Mono and Chromium, each by a file that is always there. */
    private val THREADED = setOf(
        "unityplayer.dll", "tier0.dll", "crysystem.dll", "jvm.dll", "coreclr.dll", "clr.dll",
        "mono.dll", "mono-2.0-bdwgc.dll", "mono-2.0-sgen.dll", "libcef.dll", "nw.dll",
    )
    private val UNREAL = Regex("""-win(32|64)-shipping\.exe$""")
    private val ORDINARY = setOf("", "default", "none")
    private val HELPERS = listOf(
        "redist", "unins", "setup", "install", "crashhandler", "crashreport", "vcredist", "dxsetup", "dotnet",
        "easyanticheat", "battleye",
    )
}
