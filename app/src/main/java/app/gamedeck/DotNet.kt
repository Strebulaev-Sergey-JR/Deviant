package app.gamedeck

import android.content.Context
import java.io.File
import java.io.IOException
import java.io.RandomAccessFile
import java.util.zip.ZipInputStream

/**
 * Programs of the .NET Framework, among them games made with XNA and FNA. They bring no engine for
 * their C#: Windows asks mscoree.dll for one. Ours answers with Deviant's engine (native/clr) and
 * Mono's class library, in which FNA stands for XNA (see tools/net.sh and NOTICES).
 */
object DotNet {
    /** Where the index of what a program of .NET says of itself lies among the parts of its file. */
    private const val RUNTIME_HEADER = 14

    /** Whether a program is one of .NET: its file then has a header for the engine that runs it. */
    fun managed(program: File): Boolean = try {
        RandomAccessFile(program, "r").use { file ->
            fun two() = file.read() or (file.read() shl 8)
            fun four() = two().toLong() or (two().toLong() shl 16)
            file.seek(0x3C)
            val header = four()
            // Behind the signature and the 20 bytes that all files for Windows begin with.
            val optional = header + 24
            file.seek(header)
            if (four() != 0x4550L) return false
            file.seek(optional)
            val directories = when (two()) {
                0x10B -> optional + 96
                0x20B -> optional + 112
                else -> return false
            }
            file.seek(directories - 4)
            if (four() <= RUNTIME_HEADER) return false
            file.seek(directories + RUNTIME_HEADER * 8)
            four() != 0L
        }
    } catch (e: IOException) {
        false
    }

    /**
     * What a start of a program of .NET needs beside the engine's own, which lies in [engine].
     * Puts our mscoree.dll into the Windows of the games, and unpacks the class library where that
     * was not done for this version of the app. Not for the main thread.
     */
    fun variables(context: Context, engine: File): Map<String, String> {
        val library = unpack(context)
        val windows = File(Wine(context).prefix, "drive_c/windows")
        for ((system, asset) in listOf("system32" to "clr/mscoree.dll", "syswow64" to "clr/i386/mscoree.dll")) {
            val target = File(windows, "$system/mscoree.dll")
            // It may be a link to the one of Windows, which is not to be written through.
            target.delete()
            context.assets.open(asset).use { from -> target.outputStream().use { from.copyTo(it) } }
        }
        return mapOf(
            "DEVIANT_NET" to Wine.windowsPath(library),
            "DEVIANT_ENGINE" to Wine.windowsPath(engine),
            // FNA draws through Direct3D 11, which is what Deviant draws best.
            "FNA3D_FORCE_DRIVER" to "D3D11",
        )
    }

    private fun unpack(context: Context): File {
        val all = File(context.filesDir, "clr-net")
        val version = context.packageManager.getPackageInfo(context.packageName, 0).lastUpdateTime.toString()
        val library = File(all, version)
        if (library.isDirectory) return library
        all.deleteRecursively()
        val half = File(all, "new")
        ZipInputStream(context.assets.open("clr/net.zip").buffered()).use { zip ->
            while (true) {
                val entry = zip.nextEntry ?: break
                val target = File(half, entry.name)
                if (entry.isDirectory || !target.canonicalPath.startsWith(half.canonicalPath + File.separator)) continue
                target.parentFile?.mkdirs()
                target.outputStream().use { zip.copyTo(it) }
            }
        }
        if (!half.renameTo(library)) throw IOException("the class library of .NET cannot be put in place")
        return library
    }
}
