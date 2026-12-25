package app.gamedeck

import android.system.ErrnoException
import android.system.Os
import java.io.File
import java.io.RandomAccessFile

/**
 * The Windows folder's libraries, as links to those in the [runtime]. Wine sets a Windows folder up
 * by copying its libraries there, which would take as much room again as the runtime itself. It takes
 * a link for the library it was about to copy, and so only writes down what is in it.
 */
class WindowsLibraries(private val runtime: File, private val prefix: File) {
    /** Before Windows is set up or brought up to date. */
    fun link() {
        renewLinks()
        val special = placedByName()
        for ((architecture, system) in Wine.SYSTEM_FOLDERS) {
            val folder = File(prefix, "drive_c/windows/$system").apply { mkdirs() }
            for (source in File(runtime, "lib/wine/$architecture").listFiles().orEmpty()) {
                if (source.name in special || source.extension in ELSEWHERE) continue
                val target = File(folder, source.name)
                // What a program brought along stays.
                if (target.exists() && !madeByWine(target)) continue
                Wine.link(source, target)
            }
        }
    }

    /** After that: the few that Wine still copied, to folders of their own. */
    fun replaceCopies() {
        val sources = listOf("lib/wine/aarch64-windows", "lib/wine/i386-windows", "share/wine/nls", "share/wine/winmd")
            .flatMap { File(runtime, it).listFiles().orEmpty().toList() }
            .filter { it.isFile }.groupBy { it.length() }
        visit { file ->
            if (link(file) != null) return@visit
            val same = sources[file.length()].orEmpty().sortedByDescending { it.name == file.name }
                .firstOrNull { it.readBytes().contentEquals(file.readBytes()) }
            if (same != null) Wine.link(same, file)
        }
    }

    /**
     * Links of an earlier setup may lead into a runtime that is gone. Windows cannot even begin to
     * bring itself up to date without some of these files, so each stays, but leads into the present
     * one. What is not a library, or lies there by another name, Wine may write anew instead of
     * taking it as it is. That must never go through a link into the runtime, so it becomes a copy.
     */
    private fun renewLinks() {
        val runtimes = runtime.parentFile!!.path + "/"
        visit { file ->
            val old = link(file)?.takeIf { it.startsWith(runtimes) } ?: return@visit
            val inside = old.removePrefix(runtimes).substringAfter('/')
            val source = File(runtime, inside)
            if (source.isFile && inside.startsWith("lib/") && source.name == file.name) return@visit Wine.link(source, file)
            file.delete()
            if (source.isFile) source.copyTo(file)
        }
    }

    /** Every file of Windows itself. Links to folders are not followed: one leads to the whole phone. */
    private fun visit(folder: File, act: (File) -> Unit) {
        for (file in folder.listFiles().orEmpty()) {
            if (file.isDirectory) {
                if (link(file) == null) visit(file, act)
            } else {
                act(file)
            }
        }
    }

    private fun visit(act: (File) -> Unit) {
        val drive = File(prefix, "drive_c")
        visit(File(drive, "windows"), act)
        for (programs in listOf("Program Files", "Program Files (x86)")) {
            for (name in WINDOWS_PROGRAMS) visit(File(drive, "$programs/$name"), act)
        }
    }

    private fun link(file: File): String? = try {
        Os.readlink(file.path)
    } catch (e: ErrnoException) {
        null
    }

    /** The libraries that Wine's own list puts anywhere else than all others, or leaves out. */
    private fun placedByName(): Set<String> {
        val list = File(runtime, "share/wine/wine.inf").readLines(Charsets.ISO_8859_1)
        val names = HashSet<String>()
        var listed = false
        for (line in list) {
            if (line.startsWith("[")) listed = line.startsWith("[FakeDlls")
            if (!listed || line.startsWith(";")) continue
            // "folder's number, folder below it, name, source"
            val parts = line.split(',')
            if (parts.size < 3 || parts[0] == "11" && parts[1].isEmpty() && parts.size == 3) continue
            names += parts[2].trim()
        }
        return names
    }

    private fun madeByWine(file: File): Boolean = RandomAccessFile(file, "r").use {
        val head = ByteArray(SIGNATURE_AT + SIGNATURE.length)
        it.read(head) == head.size && String(head, SIGNATURE_AT, SIGNATURE.length, Charsets.ISO_8859_1) == SIGNATURE
    }

    private companion object {
        /** Drivers and themes have folders of their own. */
        val ELSEWHERE = setOf("sys", "msstyles")

        /** What Wine puts beside the programs that a player installs. */
        val WINDOWS_PROGRAMS = listOf("Internet Explorer", "Windows Media Player", "Windows NT", "Common Files/System")

        /** Wine marks what it made right after the header that every program begins with. */
        const val SIGNATURE = "Wine builtin DLL"
        const val SIGNATURE_AT = 0x40
    }
}
