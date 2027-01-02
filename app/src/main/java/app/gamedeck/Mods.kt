package app.gamedeck

import android.content.Context
import android.net.Uri
import android.os.ParcelFileDescriptor
import android.os.StatFs
import android.provider.OpenableColumns
import app.gamedeck.local.ArchiveException
import app.gamedeck.local.Archives
import app.gamedeck.local.Sink
import app.gamedeck.play.GameSettings
import app.gamedeck.play.Programs
import app.gamedeck.play.Scripts
import java.io.File
import java.io.IOException
import java.io.OutputStream
import java.util.Locale

/**
 * What the player has added to a game from files of their own.
 *
 * Each mod keeps an unpacked copy of itself beside the game, under mods/<game>/<mod>/files. The game's
 * folder holds what the mods that are on add up to, and [apply] brings it there: it is called after
 * every change and before every start, so that an update of the game, which puts its own files back,
 * takes no mod away. A file of the game that a mod takes the place of is kept under original/.
 */
object Mods {
    class Mod(val id: String, val name: String, val on: Boolean, val base: String, val folder: File)

    /** Why a file was not taken as a mod, in [words] for the player. */
    class Refused(val words: Int, val missing: Long = 0) : IOException("a mod was not taken")

    /** More than any mod of a game that runs on a phone. */
    private const val LARGEST = 4L shl 30

    /** The libraries by which a mod loader gets into a game: Windows takes the one beside the program. */
    private val LOADERS = listOf("winhttp", "version", "winmm", "dinput8")

    /**
     * Libraries that other mods come as. Games bring some of these themselves, so they are taken
     * beside the program only where a mod has put them there. One of Direct3D passes on to ours in
     * the folder of Windows.
     */
    private val DRAWING = listOf("dxgi", "d3d8", "d3d9", "d3d10core", "d3d11", "ddraw", "opengl32")
    private val OTHERS = listOf("dsound", "dinput", "xinput1_1", "xinput1_2", "xinput1_3", "xinput1_4", "xinput9_1_0")
    private val PROXIES = LOADERS + DRAWING + OTHERS

    private const val LOG_LINES = 80
    private const val LOG_END = 64 * 1024

    private fun store(context: Context, appId: Int) = File(context.filesDir, "mods/$appId")

    fun list(context: Context, appId: Int): List<Mod> =
        store(context, appId).listFiles().orEmpty().filter { it.name.toLongOrNull() != null }.mapNotNull { folder ->
            val info = File(folder, "info").takeIf { it.isFile }?.readLines() ?: return@mapNotNull null
            if (info.size < 2) null else Mod(folder.name, info[0], info[1] == "on", info.getOrElse(2) { "" }, folder)
        }.sortedBy { it.id.toLong() }

    private fun note(folder: File, name: String, on: Boolean, base: String) =
        put(File(folder, "info"), "$name\n${if (on) "on" else "off"}\n$base\n")

    /** The folder, within the game's, of the program that Play starts: mods go beside it. */
    private fun base(context: Context, appId: Int): String {
        val root = Games.folder(context, appId)
        val program = Programs.choose(context, appId, GameSettings.load(context, appId))?.program ?: return ""
        val folder = program.parentFile ?: return ""
        return if (folder == root) "" else folder.relativeTo(root).invariantSeparatorsPath
    }

    /** Takes the archive at [from] as a mod and turns it on. Not for the main thread, and only while no game runs. */
    @Synchronized
    fun add(context: Context, appId: Int, from: Uri): String {
        val name = name(context, from)
        val work = File(store(context, appId), "new")
        work.deleteRecursively()
        work.mkdirs()
        try {
            // What another app gives may be readable only from its beginning to its end.
            val archive = File(work, "archive")
            val input = context.contentResolver.openInputStream(from) ?: throw Refused(R.string.mods_not_archive)
            input.use { source ->
                archive.outputStream().use { target ->
                    val buffer = ByteArray(1 shl 16)
                    var total = 0L
                    while (true) {
                        val count = source.read(buffer)
                        if (count < 0) break
                        total += count
                        if (total > LARGEST) throw Refused(R.string.mods_not_archive)
                        room(context, count.toLong())
                        target.write(buffer, 0, count)
                    }
                }
            }
            val base = base(context, appId)
            val game = if (base.isEmpty()) Games.folder(context, appId) else File(Games.folder(context, appId), base)
            val cyrillic = Locale.getDefault().language in listOf("ru", "uk")
            val files = File(work, "files")
            ParcelFileDescriptor.open(archive, ParcelFileDescriptor.MODE_READ_ONLY).use { opened ->
                val volumes = intArrayOf(opened.fd)
                val entries = Archives.list(volumes, cyrillic).filter { !it.directory }
                val places = places(game, name, entries.map { it.path })
                val size = entries.filter { it.path in places }.sumOf { it.size.coerceAtLeast(0) }
                // Once for the copy that is kept, once for the game's folder.
                room(context, size * 2)
                Archives.extract(volumes, cyrillic, LARGEST, object : Sink {
                    override fun directory(path: String) = Unit

                    override fun file(path: String, size: Long): OutputStream? {
                        val place = places[path] ?: return null
                        val target = File(files, place)
                        target.parentFile?.mkdirs()
                        return target.outputStream()
                    }

                    override fun failed(path: String, stream: OutputStream) = stream.close()
                })
            }
            archive.delete()
            note(work, name, true, base)
            var time = System.currentTimeMillis()
            while (File(store(context, appId), "$time").exists()) time++
            val folder = File(store(context, appId), "$time")
            if (!work.renameTo(folder)) throw IOException("the mod cannot be put in place")
            // A mod of the same name is an older one of the same: the new one takes its place.
            list(context, appId).filter { it.name == name && it.id != folder.name }.forEach { it.folder.deleteRecursively() }
            apply(context, appId, folder.name)
            return name
        } catch (e: ArchiveException) {
            throw Refused(R.string.mods_not_archive)
        } finally {
            work.deleteRecursively()
        }
    }

    /**
     * Where each file of an archive goes within the [game]'s folder. Archives of mods come in several
     * shapes: made to be unpacked into the game's folder, with a folder around that, or with no more
     * than a plugin for a loader that is there already.
     */
    private fun places(game: File, name: String, paths: List<String>): Map<String, String> {
        if (paths.isEmpty()) throw Refused(R.string.mods_empty)
        fun parts(path: String) = path.split('/')
        // The nearest folder of the archive that has a loader in it is the one to unpack.
        val root = paths.mapNotNull { path ->
            val parts = parts(path)
            val at = parts.indexOfFirst { it.equals("BepInEx", true) || it.equals("MelonLoader", true) }
            when {
                at >= 0 && at < parts.lastIndex -> parts.take(at)
                parts.last().lowercase().removeSuffix(".dll") in PROXIES && parts.last().endsWith(".dll", true) -> parts.dropLast(1)
                else -> null
            }
        }.minByOrNull { it.size }
        if (root != null) {
            val prefix = root.joinToString("") { "$it/" }
            // A pack for a mod manager has its loader one folder down, with its own description beside it.
            return paths.filter { it.startsWith(prefix) }.associateWith { it.removePrefix(prefix) }
        }
        val there = game.list().orEmpty().mapTo(HashSet()) { it.lowercase() }
        val tops = paths.mapTo(HashSet()) { parts(it).first().lowercase() }
        val wrapped = tops.size == 1 && paths.all { '/' in it } && tops.first() !in there
        val inner = if (wrapped) paths.associateWith { it.substringAfter('/') } else paths.associateWith { it }
        val loader = find(game, "BepInEx")?.isDirectory == true
        val innerTops = inner.values.mapTo(HashSet()) { parts(it).first().lowercase() }
        return when {
            innerTops.any { it in PLUGIN_FOLDERS } && loader -> inner.mapValues { (_, path) ->
                if (parts(path).first().lowercase() in PLUGIN_FOLDERS) "BepInEx/$path" else "BepInEx/plugins/$name/$path"
            }
            innerTops.any { it in there } -> inner
            paths.any { it.endsWith(".dll", true) } -> {
                if (!loader) throw Refused(R.string.mods_needs_loader)
                paths.associateWith { "BepInEx/plugins/$name/$it" }
            }
            else -> inner
        }
    }

    private val PLUGIN_FOLDERS = listOf("plugins", "patchers", "config")

    @Synchronized
    fun turn(context: Context, appId: Int, id: String, on: Boolean) {
        val mod = list(context, appId).firstOrNull { it.id == id } ?: return
        if (on) room(context, File(mod.folder, "files").walkTopDown().filter { it.isFile }.sumOf { it.length() })
        note(mod.folder, mod.name, on, mod.base)
        apply(context, appId, id.takeIf { on })
    }

    @Synchronized
    fun remove(context: Context, appId: Int, id: String) {
        val mod = list(context, appId).firstOrNull { it.id == id } ?: return
        note(mod.folder, mod.name, false, mod.base)
        apply(context, appId)
        mod.folder.deleteRecursively()
    }

    /** Takes every mod out of the game's folder and forgets them, before the game is deleted. */
    @Synchronized
    fun forget(context: Context, appId: Int) {
        val store = store(context, appId)
        if (!store.exists()) return
        list(context, appId).forEach { note(it.folder, it.name, false, it.base) }
        try {
            apply(context, appId)
        } finally {
            store.deleteRecursively()
        }
    }

    private class Wanted(val path: String, val source: File, val mod: String, val others: MutableList<File>)

    /**
     * Brings the game's folder to what the mods that are on add up to; of two that have the same file
     * the one added later wins. A file that is a mod's own, and not one of the game's, is left as it
     * is once it is there, as settings are that a mod writes over. [fresh] is the mod just turned on,
     * whose files are all put there anew.
     */
    @Synchronized
    fun apply(context: Context, appId: Int, fresh: String? = null) {
        val store = store(context, appId)
        val root = Games.folder(context, appId)
        if (!store.isDirectory || !root.isDirectory) return
        val placedList = File(store, "placed")
        val placed = if (placedList.isFile) {
            placedList.readLines().filter { it.isNotEmpty() }.associateBy { it.lowercase() }
        } else {
            emptyMap()
        }
        val wanted = LinkedHashMap<String, Wanted>()
        for (mod in list(context, appId).filter { it.on }) {
            val files = File(mod.folder, "files")
            for (file in files.walkTopDown().filter { it.isFile }) {
                val own = file.relativeTo(files).invariantSeparatorsPath
                val path = if (mod.base.isEmpty()) own else "${mod.base}/$own"
                val key = path.lowercase()
                val before = wanted[key]
                val others = before?.others ?: mutableListOf()
                others.add(file)
                wanted[key] = Wanted(path, file, mod.id, others)
            }
        }
        val originals = File(store, "original")
        fun original(key: String) = File(originals, key)
        // First what the game had is put aside, then the list is written, and only then is anything changed.
        for ((key, one) in wanted) {
            val target = resolve(root, one.path)
            // Settings are the player's once they are there: nothing of the game's.
            if (!target.isFile || settings(key)) continue
            val kept = original(key)
            // The game's own, met for the first time, or put back anew by an update.
            val games = key !in placed || kept.isFile && one.others.none { same(it, target) }
            if (games) copy(target, kept)
        }
        put(placedList, (placed + wanted.mapValues { it.value.path }).values.joinToString("\n"))
        for ((key, one) in wanted) {
            val target = resolve(root, one.path)
            val keeps = target.isFile && !original(key).isFile && one.mod != fresh && key in placed &&
                // Unless the mod that had it last is no longer on.
                one.others.size == 1 || target.isFile && settings(key) && one.mod != fresh
            if (!keeps && !(target.isFile && same(one.source, target))) copy(one.source, target)
        }
        for ((key, path) in placed) {
            if (key in wanted || settings(key)) continue
            val target = resolve(root, path)
            val kept = original(key)
            if (kept.isFile) {
                copy(kept, target)
                kept.delete()
            } else {
                target.delete()
                var folder = target.parentFile
                // Folders that are left empty go with it.
                while (folder != null && folder != root && folder.delete()) folder = folder.parentFile
            }
        }
        put(placedList, wanted.values.joinToString("\n") { it.path })
    }

    private fun settings(key: String) = "bepinex/config/" in key

    /**
     * What Wine is told for this start, or null: a loader's library beside the program is taken, as
     * Windows would, and not Wine's own of the same name.
     */
    fun overrides(context: Context, appId: Int): String? {
        if (appId == 0) return null
        val base = base(context, appId)
        val names = beside(context, appId, base)
        val placedList = File(store(context, appId), "placed")
        val placed = if (placedList.isFile) placedList.readLines().mapTo(HashSet()) { it.lowercase() } else emptySet<String>()
        val prefix = if (base.isEmpty()) "" else "${base.lowercase()}/"
        // Where our Direct3D cannot draw, a library passing on to it would end the game.
        val others = (if (Phone.drawsOwn(context)) OTHERS + DRAWING else OTHERS).filter { "$prefix$it.dll" in placed }
        val found = (LOADERS + others).filter { "$it.dll" in names }
        return if (found.isEmpty()) null else "${found.joinToString(",")}=n,b"
    }

    /** Whether the game has a loader of mods, which may ask Steam for what the game itself never does. */
    fun loaded(context: Context, appId: Int): Boolean =
        appId != 0 && beside(context, appId, base(context, appId)).let { names -> LOADERS.any { "$it.dll" in names } }

    private fun beside(context: Context, appId: Int, base: String): Set<String> {
        val folder = if (base.isEmpty()) Games.folder(context, appId) else File(Games.folder(context, appId), base)
        return folder.list().orEmpty().mapTo(HashSet()) { it.lowercase() }
    }

    /**
     * Whether there is a mod loader for a game of 64 bits: our engine for C# cannot yet let a mod change
     * the code of such a game.
     */
    fun cannotPatch(context: Context, appId: Int): Boolean {
        if (!loaded(context, appId)) return false
        val program = Programs.choose(context, appId, GameSettings.load(context, appId))?.program ?: return false
        return Scripts.of(program)?.x86 == false
    }

    /** What a report says of the mods, and of what their loader wrote down. */
    fun report(context: Context, appId: Int): List<String> {
        if (appId == 0) return emptyList()
        val lines = list(context, appId).map { "  ${if (it.on) "on" else "off"}: ${it.name}" }.toMutableList()
        overrides(context, appId)?.let { lines.add("  loader libraries: $it") }
        val root = Games.folder(context, appId)
        val base = base(context, appId)
        val folder = if (base.isEmpty()) root else File(root, base)
        val logs = listOfNotNull(find(folder, "BepInEx")?.let { find(it, "LogOutput.log") }) +
            // What goes wrong before the loader is up lands beside the program.
            folder.listFiles().orEmpty().filter { it.name.startsWith("preloader_") || it.name.startsWith("doorstop_") && it.name.endsWith(".log") }
                .sortedBy { it.lastModified() }.takeLast(1)
        for (log in logs) {
            lines.add("  ${log.name}:")
            lines.addAll(end(log).map { "    ${it.take(300)}" })
        }
        return lines
    }

    private fun end(file: File): List<String> = try {
        java.io.RandomAccessFile(file, "r").use { from ->
            val length = minOf(from.length(), LOG_END.toLong()).toInt()
            from.seek(from.length() - length)
            val bytes = ByteArray(length)
            from.readFully(bytes)
            String(bytes).lines().filter { it.isNotBlank() }.takeLast(LOG_LINES)
        }
    } catch (e: IOException) {
        emptyList()
    }

    private fun name(context: Context, uri: Uri): String {
        val told = context.contentResolver.query(uri, arrayOf(OpenableColumns.DISPLAY_NAME), null, null, null)?.use {
            if (it.moveToFirst()) it.getString(0) else null
        } ?: uri.lastPathSegment.orEmpty()
        // It becomes the name of a folder for Windows.
        return told.substringAfterLast('/').substringBeforeLast('.').filter { it.isLetterOrDigit() || it in " -_.()" }
            .take(60).trim().trimEnd('.').ifEmpty { "mod" }
    }

    private fun room(context: Context, bytes: Long) {
        val missing = bytes + Installer.SPARE - StatFs(context.filesDir.path).availableBytes
        if (missing > 0) throw Refused(R.string.error_space, missing)
    }

    /** The child of [folder] by that name as Windows compares names, or null. */
    private fun find(folder: File, name: String): File? =
        File(folder, name).takeIf { it.exists() } ?: folder.listFiles()?.firstOrNull { it.name.equals(name, ignoreCase = true) }

    private fun resolve(root: File, path: String): File =
        path.split('/').fold(root) { folder, name -> find(folder, name) ?: File(folder, name) }

    private fun same(one: File, other: File): Boolean {
        if (one.length() != other.length()) return false
        one.inputStream().buffered().use { a ->
            other.inputStream().buffered().use { b ->
                while (true) {
                    val byte = a.read()
                    if (byte != b.read()) return false
                    if (byte < 0) return true
                }
            }
        }
    }

    /** Whole or not at all. */
    private fun copy(from: File, to: File) {
        to.parentFile?.mkdirs()
        val half = File(to.parentFile, "${to.name}.new")
        from.copyTo(half, overwrite = true)
        if (!half.renameTo(to)) throw IOException("a file of a mod cannot be put in place")
    }

    private fun put(file: File, words: String) {
        val half = File(file.parentFile, "${file.name}.new")
        half.writeText(words)
        if (!half.renameTo(file)) throw IOException("${file.name} cannot be written")
    }
}
