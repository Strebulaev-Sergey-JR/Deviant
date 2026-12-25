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
    fun choose(context: Context, appId: Int, settings: GameSettings): Start? {
        val root = Games.folder(context, appId)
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
        val start = listed.firstNotNullOfOrNull(::start)
            ?: all(root).firstOrNull()?.let { Start(it, "", it.parentFile ?: root) }
            ?: return null
        return if (settings.arguments.isEmpty()) start else Start(start.program, settings.arguments, start.folder)
    }

    /** Every program of a game that could be the game, the biggest first. */
    fun all(root: File): List<File> = root.walkTopDown().maxDepth(5)
        .filter { it.isFile && it.name.endsWith(".exe", ignoreCase = true) }
        .filter { file -> HELPERS.none { it in file.path.removePrefix(root.path).lowercase() } }
        .sortedByDescending { it.length() }
        .toList()

    /**
     * Whether the game is made with an engine that is known to crash when its threads see memory
     * change out of order. Unity hands every command of its drawing to another thread that way.
     */
    fun needsOrder(root: File): Boolean = root.walkTopDown().maxDepth(3).any { file ->
        file.name.equals("UnityPlayer.dll", ignoreCase = true) ||
            // Older ones have it all in the program itself, but always this folder beside it.
            file.name.endsWith("_Data") && UNITY_FILES.any { File(file, it).exists() }
    }

    private val UNITY_FILES = listOf("globalgamemanagers", "data.unity3d", "mainData")
    private val ORDINARY = setOf("", "default", "none")
    private val HELPERS = listOf(
        "redist", "unins", "setup", "install", "crashhandler", "crashreport", "vcredist", "dxsetup", "dotnet",
        "easyanticheat", "battleye",
    )
}
