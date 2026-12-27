package app.gamedeck.stores.gog

import android.content.Context
import android.util.Log
import app.gamedeck.Games
import app.gamedeck.Registry
import app.gamedeck.Wine
import app.gamedeck.play.LaunchOption
import app.gamedeck.play.Programs
import app.gamedeck.stores.StoreFiles
import org.json.JSONArray
import org.json.JSONObject
import java.io.File
import java.io.IOException

/**
 * How a game of GOG is started. It asks nothing of any client and works without a network: GOG's
 * own file in the game's folder names the program, and a script beside it what Windows is to know first.
 */
object GogLaunch {
    /** Once its files are there: writes down how GOG starts it. */
    fun installed(context: Context, appId: Int, id: String) {
        val folder = Games.folder(context, appId)
        val info = found(folder, "goggame-$id.info") ?: return
        val tasks = JSONObject(info.readText().removePrefix("\uFEFF")).optJSONArray("playTasks") ?: return
        val files = (0 until tasks.length()).map(tasks::getJSONObject).filter { it.optString("type") == "FileTask" }
        val task = files.firstOrNull { it.optBoolean("isPrimary") } ?: files.firstOrNull { it.optString("category") == "game" } ?: return
        // Paths in the file count from the folder it lies in.
        val base = info.parentFile?.relativeTo(folder)?.invariantSeparatorsPath.orEmpty()
        fun from(path: String) = listOf(base, path.replace('\\', '/')).filter { it.isNotEmpty() }.joinToString("/")
        val program = task.optString("path").takeIf { it.isNotEmpty() && !task.isNull("path") } ?: return
        val working = if (task.isNull("workingDir")) "" else task.optString("workingDir")
        Programs.save(
            context, appId,
            listOf(
                LaunchOption(
                    from(program), if (task.isNull("arguments")) "" else task.optString("arguments"),
                    from(working).ifEmpty { "." }, "default", "windows", "", "", task.optString("name"),
                ),
            ),
        )
    }

    /** A file by its name in the game's folder or a few folders down, however its letters are written. */
    private fun found(folder: File, name: String): File? =
        folder.walkTopDown().maxDepth(3).firstOrNull { it.isFile && it.name.equals(name, ignoreCase = true) }

    /**
     * What a game needs done in Windows before its first start, once for each build: installers it
     * brings, and the entries that GOG's script would make. Windows must be set up already, and not running.
     */
    fun prepare(context: Context, wine: Wine, appId: Int, id: String) {
        val about = StoreFiles.read(context, appId)
        val build = about.optString("build")
        val done = File(wine.prefix, ".store$appId")
        if (done.isFile && done.readText() == build) return
        val folder = Games.folder(context, appId)
        val installers = about.optJSONArray("redist") ?: JSONArray()
        for (i in 0 until installers.length()) {
            val one = installers.getJSONObject(i)
            val program = Programs.resolve(folder, one.getString("path"))?.takeIf { it.isFile } ?: continue
            run(wine, program, one.optString("arguments"))
        }
        wine.stop()
        val products = about.optJSONArray("products") ?: JSONArray().put(id)
        for (i in 0 until products.length()) script(context, wine, folder, products.getString(i))
        done.writeText(build)
    }

    private fun run(wine: Wine, program: File, arguments: String) {
        val words = arguments.split(' ').filter { it.isNotEmpty() }.toTypedArray()
        try {
            if (program.extension.equals("msi", ignoreCase = true)) {
                wine.run(SETUP, "C:\\windows\\system32\\msiexec.exe", "/i", Wine.windowsPath(program), "/qb")
            } else {
                wine.run(SETUP, Wine.windowsPath(program), *words)
            }
        } catch (e: IOException) {
            // Most games start without them, and the runtime has much of what they bring.
            Log.w("Deviant", "a game's installer did not finish: ${program.name}")
        }
    }

    /**
     * The steps of goggame-<id>.script that change the registry, copy files or write settings. GOG
     * has a program of its own for this, which needs a screen before the game's desktop is there.
     */
    private fun script(context: Context, wine: Wine, folder: File, id: String) {
        val file = found(folder, "goggame-$id.script") ?: return
        val actions = try {
            JSONObject(file.readText().removePrefix("\uFEFF")).optJSONArray("actions") ?: return
        } catch (e: org.json.JSONException) {
            return
        }
        val support = File(folder, "${GogContent.SUPPORT}/$id")
        val variables = mapOf(
            "app" to Wine.windowsPath(folder),
            "support" to Wine.windowsPath(support),
            "supportdir" to Wine.windowsPath(support),
            "productid" to id,
            "userdocs" to "C:\\users\\steamuser\\Documents",
            "localappdata" to "C:\\users\\steamuser\\AppData\\Local",
        )
        fun expand(text: String) = VARIABLE.replace(text) {
            variables[(it.groups[1] ?: it.groups[2])!!.value.lowercase()] ?: it.value
        }
        val machine = Registry(File(wine.prefix, "system.reg"))
        val user = Registry(File(wine.prefix, "user.reg"))
        for (i in 0 until actions.length()) {
            val install = actions.getJSONObject(i).optJSONObject("install") ?: continue
            val arguments = install.optJSONObject("arguments") ?: continue
            when (install.optString("action").lowercase()) {
                "setregistry" -> {
                    var key = arguments.optString("subkey").trim('\\')
                    val local = arguments.optString("root").equals("HKEY_LOCAL_MACHINE", ignoreCase = true)
                    val into = if (local) machine else user
                    // GOG's games are told to the 32-bit side of Windows.
                    if (local && key.startsWith("SOFTWARE\\", ignoreCase = true) && !key.contains("Wow6432Node", ignoreCase = true)) {
                        key = "Software\\Wow6432Node\\" + key.substring("SOFTWARE\\".length)
                    }
                    if (key.isEmpty()) continue
                    val name = arguments.optString("valueName").ifEmpty { null }
                    val data = expand(arguments.optString("valueData"))
                    when (arguments.optString("valueType").lowercase()) {
                        "dword" -> data.toLongOrNull()?.let { into.set(key, name, it.toInt()) }
                        "binary" -> Log.i("Deviant", "a binary entry of GOG's script is left out")
                        else -> into.set(key, name, data)
                    }
                }
                "supportdata" -> {
                    val target = inside(context, folder, wine, expand(arguments.optString("target"))) ?: continue
                    val source = arguments.optString("source").takeIf { it.isNotEmpty() }
                        ?.let { inside(context, folder, wine, expand(it)) }
                    if (source != null && source.isFile) {
                        if (arguments.optBoolean("overwrite", true) || !target.exists()) {
                            target.parentFile?.mkdirs()
                            source.copyTo(target, overwrite = true)
                        }
                    } else if (arguments.optString("type").equals("folder", ignoreCase = true)) {
                        target.mkdirs()
                        source?.takeIf { it.isDirectory }?.copyRecursively(target, arguments.optBoolean("overwrite", true)) { _, _ -> OnErrorAction.SKIP }
                    }
                }
                "setini" -> {
                    val target = inside(context, folder, wine, expand(arguments.optString("filename"))) ?: continue
                    ini(target, arguments.optString("section"), arguments.optString("keyName"), expand(arguments.optString("keyValue")))
                }
            }
        }
        machine.save()
        user.save()
    }

    /** The file a Windows path of a script means, if it lies in the game's folder or in Windows' own. */
    private fun inside(context: Context, folder: File, wine: Wine, windows: String): File? {
        val path = windows.replace('\\', '/')
        val (root, rest) = when {
            path.startsWith("Z:", ignoreCase = true) -> {
                val whole = File(path.substring(2))
                val base = listOf(folder, context.filesDir).firstOrNull { whole.path.startsWith(it.path + "/") } ?: return null
                base to whole.path.substring(base.path.length + 1)
            }
            path.startsWith("C:/", ignoreCase = true) -> File(wine.prefix, "drive_c") to path.substring(3)
            ':' in path -> return null
            else -> folder to path
        }
        if (rest.split('/').any { it == ".." }) return null
        return Programs.resolve(root, rest) ?: File(root, rest)
    }

    private fun ini(file: File, section: String, key: String, value: String) {
        if (section.isEmpty() || key.isEmpty()) return
        val lines = if (file.isFile) file.readLines(Charsets.ISO_8859_1).toMutableList() else mutableListOf()
        var start = lines.indexOfFirst { it.trim().equals("[$section]", ignoreCase = true) }
        if (start < 0) {
            lines += "[$section]"
            start = lines.lastIndex
        }
        var at = start + 1
        while (at < lines.size && !lines[at].trimStart().startsWith("[")) {
            if (lines[at].substringBefore('=').trim().equals(key, ignoreCase = true)) break
            at++
        }
        val line = "$key=$value"
        if (at < lines.size && !lines[at].trimStart().startsWith("[")) lines[at] = line else lines.add(start + 1, line)
        file.parentFile?.mkdirs()
        file.writeText(lines.joinToString("") { "$it\r\n" }, Charsets.ISO_8859_1)
    }

    private const val SETUP = 180L
    private val VARIABLE = Regex("\\{([A-Za-z]+)\\}|%([A-Za-z]+)%")
}
