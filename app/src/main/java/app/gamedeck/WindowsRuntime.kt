package app.gamedeck

import android.content.Context
import android.os.StatFs
import android.system.Os
import com.github.luben.zstd.ZstdInputStream
import org.tukaani.xz.XZInputStream
import java.io.BufferedInputStream
import java.io.File
import java.io.IOException
import java.net.URL
import java.security.DigestInputStream
import java.security.MessageDigest
import java.util.concurrent.ExecutionException
import java.util.concurrent.Executors
import java.util.concurrent.TimeUnit
import java.util.concurrent.TimeoutException

/**
 * What runs Windows programs: Wine, FEX and the graphics translators, built from source by this
 * repository's "runtime" workflow. It is too big for the APK, so the app downloads the archives named
 * here and accepts them only with these checksums.
 */
object WindowsRuntime {
    private const val NAME = "amphora-wine-11.0-ef4ea8d32f17-fex-89de358-gfx-cd3206e7-armv8-opt-legacy-e3832e3d"
    private const val FROM = "https://github.com/Strebulaev-Sergey-JR/Deviant/releases/download/$NAME"

    /** One archive of the runtime. Some hold only what one kind of graphics chip is [needed] for. */
    private class Part(val file: String, val sha256: String, val size: Long, val needed: () -> Boolean = { true })

    private val PARTS = listOf(
        Part("$NAME.tar.xz", "5aeb3c26837abe17294c9e33dc79f4f02fc17e6ff1a25e7310ced59fc16bf6b1", 87_389_856L),
    )

    /** With what [unneeded] leaves out and without what lies in it as zeros. */
    private const val UNPACKED = 540_000_000L

    /** Raise when [unneeded] names something more, so existing installs lose it too. */
    private const val TRIMMED = "1"

    private const val ASIAN_FONT = "NotoSansCJK-Regular.ttc"

    /** The phone's own copy of the largest font in the runtime. */
    val asianFont: File? by lazy { File("/system/fonts/$ASIAN_FONT").takeIf { it.canRead() } }

    fun folder(context: Context) = File(context.filesDir, "runtime/$NAME")

    fun installed(context: Context) = folder(context).isDirectory

    private fun archive(context: Context, part: Part) = File(context.cacheDir, part.file)

    private fun percent(context: Context, parts: List<Part>) =
        (parts.sumOf { minOf(archive(context, it).length(), it.size) } * 100 / parts.sumOf { it.size }).toInt()

    /** How much of the download is here, in percent, or null when there is nothing left of it to wait for. */
    fun arrived(context: Context): Int? =
        if (installed(context)) null else percent(context, PARTS.filter { it.needed() }).takeIf { it < 100 }

    /** The room on the disk that it still has to take. */
    fun missing(context: Context): Long =
        if (installed(context)) 0L
        else UNPACKED + PARTS.filter { it.needed() }.sumOf { it.size - minOf(archive(context, it).length(), it.size) }

    /**
     * Downloads and unpacks unless that is already done. An archive is unpacked and its checksum
     * taken while it still arrives, so little is left to do once it has. Nothing in it is used before
     * the checksum is found right. An interrupted download continues.
     */
    fun install(context: Context, step: (String) -> Unit) {
        val target = folder(context)
        if (target.isDirectory) return trim(target)
        val parts = PARTS.filter { it.needed() }
        val missing = missing(context)
        if (StatFs(context.filesDir.path).availableBytes < missing) {
            throw IOException(context.getString(R.string.error_space, context.size(missing)))
        }

        // Older versions and half-unpacked folders go first.
        val parent = target.parentFile!!
        parent.deleteRecursively()
        val staging = File(parent, "staging")
        if (!staging.mkdirs()) throw IOException("Cannot create the runtime folder")

        val without = unneeded()
        val workers = Executors.newFixedThreadPool(parts.size)
        try {
            val works = parts.map { part ->
                workers.submit { unpack(context, part, archive(context, part), staging, without) }
            }
            var said = -1
            for (work in works) {
                while (true) {
                    try {
                        work.get(300, TimeUnit.MILLISECONDS)
                        break
                    } catch (e: TimeoutException) {
                        val now = percent(context, parts)
                        if (now != said) step(context.getString(if (now < 100) R.string.step_download else R.string.step_unpack, now))
                        said = now
                    }
                }
            }
        } catch (e: ExecutionException) {
            throw e.cause ?: e
        } finally {
            workers.shutdownNow()
        }
        File(staging, ".trimmed").writeText(TRIMMED)
        if (!staging.renameTo(target)) throw IOException("Cannot move the runtime into place")
        for (part in parts) archive(context, part).delete()
    }

    private fun unpack(context: Context, part: Part, archive: File, into: File, without: List<String>) {
        val digest = MessageDigest.getInstance("SHA-256")
        Arrival(URL("$FROM/${part.file}"), archive, part.size).use { arrival ->
            val packed = BufferedInputStream(DigestInputStream(arrival, digest), 1 shl 18)
            val buffer = ByteArray(1 shl 16)
            try {
                (if (part.file.endsWith(".zst")) ZstdInputStream(packed) else XZInputStream(packed)).use { files ->
                    untar(files, into, without)
                    // What follows the last file belongs to the checksum as well.
                    while (files.read(buffer) >= 0) Unit
                    while (packed.read(buffer) >= 0) Unit
                }
            } catch (e: IOException) {
                // Nothing wrong with the archive if it did not come through at all.
                arrival.failure?.let { throw it }
                archive.delete()
                throw IOException(context.getString(R.string.error_download), e)
            }
        }
        if (digest.digest().joinToString("") { "%02x".format(it) } != part.sha256) {
            archive.delete()
            throw IOException(context.getString(R.string.error_download))
        }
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
}
