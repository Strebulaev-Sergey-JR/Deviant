package app.gamedeck

import android.content.Context
import android.os.StatFs
import android.system.Os
import org.tukaani.xz.XZInputStream
import java.io.BufferedInputStream
import java.io.File
import java.io.IOException
import java.net.HttpURLConnection
import java.net.URL
import java.security.MessageDigest

/**
 * What runs Windows programs: Wine, FEX and the graphics translators, built from source by this
 * repository's "runtime" workflow. It is too big for the APK, so the app downloads the one archive
 * named here and accepts it only with this checksum.
 */
object WindowsRuntime {
    private const val NAME = "amphora-wine-11.0-ef4ea8d32f17-fex-89de358-gfx-cd3206e7-armv8-opt-legacy-d6b11633"
    private const val URL_ = "https://github.com/Strebulaev-Sergey-JR/Deviant/releases/download/$NAME/$NAME.tar.xz"
    private const val SHA256 = "c0b57796899ffd3ba81194e4342848fa7e2fa672fd273f6ff97d5520f81aa3c2"
    private const val SIZE = 87_387_748L
    /** With what [unneeded] leaves out and without what lies in it as zeros. */
    private const val UNPACKED = 540_000_000L

    /** Raise when [unneeded] names something more, so existing installs lose it too. */
    private const val TRIMMED = "1"

    private const val ASIAN_FONT = "NotoSansCJK-Regular.ttc"

    /** The phone's own copy of the largest font in the runtime. */
    val asianFont: File? by lazy { File("/system/fonts/$ASIAN_FONT").takeIf { it.canRead() } }

    fun folder(context: Context) = File(context.filesDir, "runtime/$NAME")

    fun installed(context: Context) = folder(context).isDirectory

    /** Downloads and unpacks unless that is already done. An interrupted download continues. */
    fun install(context: Context, step: (String) -> Unit) {
        val target = folder(context)
        if (target.isDirectory) return trim(target)
        val archive = File(context.cacheDir, "$NAME.tar.xz")
        val free = StatFs(context.filesDir.path).availableBytes
        if (free < UNPACKED + SIZE - archive.length()) throw IOException(context.getString(R.string.error_space, context.size(UNPACKED + SIZE)))

        download(archive) { step(context.getString(R.string.step_download, it)) }
        step(context.getString(R.string.step_check))
        if (sha256(archive) != SHA256) {
            archive.delete()
            throw IOException(context.getString(R.string.error_download))
        }

        step(context.getString(R.string.step_unpack))
        // Older versions and half-unpacked folders go first.
        val parent = target.parentFile!!
        parent.deleteRecursively()
        val staging = File(parent, "staging")
        if (!staging.mkdirs()) throw IOException("Cannot create the runtime folder")
        XZInputStream(BufferedInputStream(archive.inputStream(), 1 shl 20)).use {
            untar(it, staging, unneeded())
        }
        File(staging, ".trimmed").writeText(TRIMMED)
        if (!staging.renameTo(target)) throw IOException("Cannot move the runtime into place")
        archive.delete()
    }

    /** Files of the runtime, or the beginnings of their names, that this phone has no use for. */
    private fun unneeded(): List<String> = Phone.unusedTranslators +
        // The on-screen keyboard of Windows. Wine's desktop starts it if it is there, and it is a whole
        // process beside the game; the phone has a keyboard of its own.
        listOf("lib/wine/aarch64-windows/tabtip.exe", "lib/wine/i386-windows/tabtip.exe") +
        (if (asianFont != null) listOf("share/fonts/$ASIAN_FONT") else emptyList())

    /** Makes a runtime unpacked by an earlier version as small as one unpacked now. */
    private fun trim(runtime: File) {
        val done = File(runtime, ".trimmed")
        if (done.isFile && done.readText() == TRIMMED) return
        val without = unneeded()
        val buffer = ByteArray(256 * 1024)
        for (file in runtime.walkTopDown().filter { it.isFile }.toList()) {
            val name = file.relativeTo(runtime).path
            // A copy that was not finished goes as well.
            if (without.any(name::startsWith) || name.endsWith(".part")) {
                file.delete()
                continue
            }
            if (!name.endsWith(".dll") && !name.endsWith(".exe") && !name.endsWith(".drv") && !name.endsWith(".sys")) continue
            val copy = File(file.path + ".part")
            file.inputStream().use { writeWithHoles(it, file.length(), copy, buffer) }
            val gain = Os.stat(file.path).st_blocks - Os.stat(copy.path).st_blocks
            if (gain <= 0 || !copy.renameTo(file)) copy.delete()
        }
        done.writeText(TRIMMED)
    }

    private fun download(archive: File, step: (percent: Int) -> Unit) {
        val have = archive.length()
        if (have == SIZE) return
        val connection = URL(URL_).openConnection() as HttpURLConnection
        try {
            connection.connectTimeout = 15_000
            connection.readTimeout = 30_000
            if (have in 1 until SIZE) connection.setRequestProperty("Range", "bytes=$have-")
            val resumed = connection.responseCode == 206
            if (!resumed && connection.responseCode != 200) throw IOException("HTTP ${connection.responseCode}")
            var done = if (resumed) have else 0L
            var shown = -1L
            connection.inputStream.use { input ->
                java.io.FileOutputStream(archive, resumed).use { output ->
                    val buffer = ByteArray(256 * 1024)
                    while (true) {
                        val count = input.read(buffer)
                        if (count < 0) break
                        output.write(buffer, 0, count)
                        done += count
                        val percent = done * 100 / SIZE
                        if (percent != shown) {
                            shown = percent
                            step(percent.toInt())
                        }
                    }
                }
            }
        } finally {
            connection.disconnect()
        }
    }

    private fun sha256(file: File): String {
        val digest = MessageDigest.getInstance("SHA-256")
        file.inputStream().use { input ->
            val buffer = ByteArray(256 * 1024)
            while (true) {
                val count = input.read(buffer)
                if (count < 0) break
                digest.update(buffer, 0, count)
            }
        }
        return digest.digest().joinToString("") { "%02x".format(it) }
    }
}
