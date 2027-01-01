package app.gamedeck.play

import android.content.Context
import android.util.Log
import app.gamedeck.Games
import app.gamedeck.Registry
import app.gamedeck.Wine
import java.io.File
import java.io.IOException

/**
 * What Steam does once before a game's first start, as the game's own install scripts tell it: the
 * entries of the registry, and the installers of what Wine does not bring itself, such as PhysX,
 * OpenAL or a publisher's launcher. Windows must be set up already, and not running.
 */
object InstallScripts {
    /** Folders of Steam's shared installers that a game gets. Wine has what Visual C++ and DirectX would install. */
    private val NEEDED = setOf("physx", "openal", "xna")

    /** Installers of what Wine has, or cannot take. */
    private val COVERED = listOf("vcredist", "vc_redist", "dxsetup", "directx", "dotnet", "ndp4")

    /** Whether a file of a game's folder for installers, by its path in the game, is of one that is needed. */
    fun needed(path: String): Boolean = path.split('/').getOrNull(1)?.lowercase() in NEEDED

    /** Whether there is something to do that has not been done for the game's files as they are now. */
    fun due(context: Context, wine: Wine, appId: Int): Boolean =
        done(wine, appId).let { !it.isFile || it.readText() != Games.completed(context, appId).toString() }

    private fun done(wine: Wine, appId: Int) = File(wine.prefix, ".scripts$appId")

    private class Script(val registry: List<Node>, val runs: List<Node>)

    fun run(context: Context, wine: Wine, appId: Int, installing: () -> Unit) {
        val completed = Games.completed(context, appId)
        if (completed == 0L || !due(context, wine, appId)) return
        val folder = Games.folder(context, appId)
        val scripts = scripts(folder)
        if (scripts.isNotEmpty()) {
            val variables = variables(folder)
            wine.stop()
            var machine = Registry(File(wine.prefix, "system.reg"))
            var user = Registry(File(wine.prefix, "user.reg"))
            val pending = scripts.flatMap { it.runs }.filter { wanted(it) && !ran(it, machine, user) }
            val finished = ArrayList<Node>()
            if (pending.isNotEmpty()) installing()
            for (one in pending) if (install(wine, folder, one, variables)) finished += one
            if (pending.isNotEmpty()) {
                // An installer may hand over to another program and end before the work is done.
                wine.settle(SETTLE)
                wine.stop()
                // Wine has written its registry anew as it ended.
                machine = Registry(File(wine.prefix, "system.reg"))
                user = Registry(File(wine.prefix, "user.reg"))
            }
            for (script in scripts) for (key in script.registry) write(key, variables, machine, user)
            for (one in finished) mark(one, machine, user)
            machine.save()
            user.save()
        }
        done(wine, appId).writeText(completed.toString())
    }

    private fun scripts(folder: File): List<Script> = folder.walkTopDown().maxDepth(DEPTH)
        .filter { it.extension.equals("vdf", ignoreCase = true) && it.isFile && it.length() < LARGEST }
        .mapNotNull { file ->
            val root = try {
                parse(file.readText().removePrefix("\uFEFF")).firstOrNull { it.name.equals("InstallScript", ignoreCase = true) }
            } catch (e: IOException) {
                null
            } ?: return@mapNotNull null
            Script(root.child("Registry")?.children.orEmpty(), root.child("Run Process")?.children.orEmpty())
        }.toList()

    /** Whether what an entry asks of Windows is what this one is. */
    private fun wanted(run: Node): Boolean {
        val asked = run.child("Requirement_OS") ?: return true
        if (asked.value("Is64BitWindows") == "0") return false
        val version = asked.value("OSType")
        return version.isNullOrEmpty() || "10" in version
    }

    /** The key and the value's name by which Steam remembers that an entry has run. */
    private fun mark(run: Node): Pair<String, String>? {
        val whole = run.value("HasRunKey")?.trim('\\') ?: return null
        return whole to run.name
    }

    private fun ran(run: Node, machine: Registry, user: Registry): Boolean {
        val (whole, name) = mark(run) ?: return false
        val (registry, keys) = place(whole, machine, user) ?: return false
        return keys.any { registry.number(it, name) >= (run.value("MinimumHasRunValue")?.toIntOrNull() ?: 1) }
    }

    private fun mark(run: Node, machine: Registry, user: Registry) {
        val (whole, name) = mark(run) ?: return
        val (registry, keys) = place(whole, machine, user) ?: return
        val value = run.value("MinimumHasRunValue")?.toIntOrNull() ?: 1
        for (key in keys) registry.set(key, name, value)
    }

    /**
     * The file of the registry for a key by its whole name, and the keys in it. Steam is a 32-bit
     * program, so what it writes lands on the 32-bit side; a 64-bit game looks on the other.
     */
    private fun place(whole: String, machine: Registry, user: Registry): Pair<Registry, List<String>>? {
        val hive = whole.substringBefore('\\').uppercase()
        val key = whole.substringAfter('\\', "").trim('\\')
        if (key.isEmpty()) return null
        return when (hive) {
            "HKEY_CURRENT_USER", "HKCU" -> user to listOf(key)
            "HKEY_CLASSES_ROOT", "HKCR" -> machine to listOf("Software\\Classes\\$key")
            "HKEY_LOCAL_MACHINE", "HKLM", "HKEY_LOCAL_MACHINE_WOW64_32" -> {
                val software = key.startsWith("SOFTWARE\\", ignoreCase = true) && !key.contains("Wow6432Node", ignoreCase = true)
                machine to if (software) listOf(key, "Software\\Wow6432Node\\" + key.substring("SOFTWARE\\".length)) else listOf(key)
            }
            "HKEY_LOCAL_MACHINE_WOW64_64" -> machine to listOf(key)
            else -> null
        }
    }

    private fun write(key: Node, variables: Map<String, String>, machine: Registry, user: Registry) {
        val (registry, keys) = place(key.name, machine, user) ?: return
        for (type in listOf("string", "dword")) {
            val block = key.child(type) ?: continue
            // Blocks within it hold what is for one language only. The games are downloaded in English.
            val values = block.children.filter { it.text != null } + block.child("english")?.children.orEmpty().filter { it.text != null }
            for (value in values) {
                val name = value.name.takeUnless { it.isEmpty() || it.equals("(Default)", ignoreCase = true) }
                val text = expand(value.text.orEmpty(), variables)
                for (one in keys) {
                    if (type == "string") registry.set(one, name, text)
                    else text.toLongOrNull()?.let { registry.set(one, name, it.toInt()) }
                }
            }
        }
    }

    /** True if every program of the entry ended well. */
    private fun install(wine: Wine, folder: File, run: Node, variables: Map<String, String>): Boolean {
        var well = false
        for (n in 1..MOST_PROCESSES) {
            val path = run.value("process $n") ?: break
            val program = expand(path.trim('"'), variables)
            val name = program.substringAfterLast('\\').lowercase()
            if (COVERED.any { it in name || it in run.name.lowercase() }) continue
            // Only what the game brought along runs.
            if (!program.startsWith(variables.getValue("installdir") + "\\", ignoreCase = true)) continue
            val file = Programs.resolve(folder, program.substring(variables.getValue("installdir").length + 1))
            if (file == null || !file.isFile) continue
            val arguments = words(expand(run.value("command $n").orEmpty(), variables))
            try {
                if (file.extension.equals("msi", ignoreCase = true)) {
                    val quiet = if (arguments.any { it.startsWith("/q", ignoreCase = true) }) emptyList() else listOf("/qn")
                    wine.run(SETUP, "C:\\windows\\system32\\msiexec.exe", "/i", Wine.windowsPath(file), *(arguments + quiet).toTypedArray())
                } else {
                    wine.run(SETUP, Wine.windowsPath(file), *arguments.toTypedArray())
                }
                well = true
            } catch (e: IOException) {
                // Many games start without it, so the start goes on.
                Log.w("Deviant", "a game's installer did not finish: ${file.name}: ${e.message}")
                return false
            }
        }
        return well
    }

    private fun words(line: String) = WORD.findAll(line).map { it.value.replace("\"", "") }.toList()

    private fun variables(folder: File) = mapOf(
        "installdir" to Wine.windowsPath(folder),
        "rootdrive" to "Z:",
        "appdata" to "C:\\users\\steamuser\\AppData\\Roaming",
        "localappdata" to "C:\\users\\steamuser\\AppData\\Local",
        "user_mydocs" to "C:\\users\\steamuser\\Documents",
        "common_mydocs" to "C:\\users\\Public\\Documents",
        "windir" to "C:\\windows",
        "steampath" to "C:\\Program Files (x86)\\Steam",
        "programdata" to "C:\\ProgramData",
        "programfiles" to "C:\\Program Files",
        "programfiles(x86)" to "C:\\Program Files (x86)",
    )

    private fun expand(text: String, variables: Map<String, String>) =
        VARIABLE.replace(text) { variables[it.groupValues[1].lowercase()] ?: it.value }

    /** One entry of Valve's text format: a name with either words or entries of its own. */
    private class Node(val name: String, val text: String?, val children: List<Node>) {
        fun child(name: String) = children.firstOrNull { it.text == null && it.name.equals(name, ignoreCase = true) }

        fun value(name: String) = children.firstOrNull { it.name.equals(name, ignoreCase = true) }?.text
    }

    private fun parse(source: String): List<Node> {
        val tokens = TOKEN.findAll(source).mapNotNull { found ->
            val token = found.value
            when {
                token.startsWith("//") -> null
                token == "{" || token == "}" -> token to false
                token.startsWith('"') -> ESCAPE.replace(token.removeSurrounding("\"")) {
                    when (val letter = it.groupValues[1]) {
                        "n" -> "\n"
                        "t" -> "\t"
                        else -> letter
                    }
                } to true
                else -> token to true
            }
        }.iterator()
        fun block(depth: Int): List<Node> {
            if (depth > 16) throw IOException("Nested too deep")
            val all = ArrayList<Node>()
            while (tokens.hasNext()) {
                val (name, words) = tokens.next()
                if (!words) {
                    if (name == "}") break
                    continue
                }
                if (!tokens.hasNext()) break
                val (next, isText) = tokens.next()
                all += if (!isText && next == "{") Node(name, null, block(depth + 1)) else Node(name, next, emptyList())
            }
            return all
        }
        return block(0)
    }

    private val TOKEN = Regex("//[^\\n]*|[\\{\\}]|\"(?:\\\\.|[^\"\\\\])*\"|[^\\s\\{\\}\"]+")
    private val ESCAPE = Regex("\\\\(.)")
    private val VARIABLE = Regex("%([^%\\\\]+)%")
    private val WORD = Regex("(?:[^\\s\"]|\"[^\"]*\")+")

    private const val DEPTH = 5
    private const val LARGEST = 256L * 1024
    private const val MOST_PROCESSES = 8
    private const val SETUP = 600L
    private const val SETTLE = 120L
}
