package app.gamedeck

import android.content.Context
import android.os.StatFs
import android.util.Log
import com.github.luben.zstd.ZstdInputStream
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
 * What runs Windows programs: Wine and the graphics translators, built from source by this
 * repository's "runtime" workflow. It is too big for the APK, so the app downloads the archives named
 * here and accepts them only with these checksums.
 */
object WindowsRuntime {
    private const val NAME = "amphora-wine-11.0-ef4ea8d32f17-gfx-0bb4d481-armv8-opt-e50edf14"
    private const val FROM = "https://github.com/Strebulaev-Sergey-JR/Deviant/releases/download/$NAME"

    /** One archive of the runtime. Some hold what is [needed] only on some phones. */
    private class Part(val file: String, val sha256: String, val size: Long, val needed: () -> Boolean = { true })

    private val PARTS = listOf(
        Part("$NAME.tar.zst", "ecb8a071e1e9ab021b0879938c22231a137c3f14543fa87546065d6cb5723a36", 63_709_660L),
        Part("$NAME-adreno.tar.zst", "b22e856d84efa731e0fbccb8ee18c4c241dae6321fd241473f8c45347cf4187a", 2_084_992L, { Phone.adreno }),
        Part("$NAME-newer.tar.zst", "0baf991cdf5fd073781eeac6226d1aa1bba41c6993fbf2d09003056f9d1bbc0b", 3_068_800L, { Phone.mayNeedNewer }),
        Part("$NAME-asian.tar.zst", "c0d841af3beaa2a26d7b7fb539d59eb6aa3176e3b29919f572c1a61106fe3166", 9_307_954L, { asianFont == null }),
    )

    /**
     * A part that is fetched only once a program has asked for what is in it, which Wine says in its
     * log with the words [asked]. It brings the folder [brings], which takes [room] unpacked.
     */
    private class Later(val part: Part, val asked: String, val brings: String, val room: Long)

    /**
     * Empty while the runtime named above has no such part. The one that the "runtime" workflow makes
     * for HTML windows is listed here as:
     * `Later(Part("$NAME-html.tar.zst", sha256, size), "Could not find Wine Gecko", "share/wine/gecko", 230_000_000L)`.
     */
    private val LATER = listOf<Later>()

    /** The most that all of it takes, without what lies in it as zeros. */
    private const val UNPACKED = 540_000_000L

    /** The phone's own copy of the largest font in the runtime. */
    val asianFont: File? by lazy { File("/system/fonts/NotoSansCJK-Regular.ttc").takeIf { it.canRead() } }

    fun folder(context: Context) = File(context.filesDir, "runtime/$NAME")

    fun installed(context: Context) = folder(context).isDirectory

    private fun archive(context: Context, part: Part) = File(context.cacheDir, part.file)

    private fun percent(context: Context, parts: List<Part>) =
        (parts.sumOf { minOf(archive(context, it).length(), it.size) } * 100 / parts.sumOf { it.size }).toInt()

    /** How much of the download is here, in percent, or null when there is nothing left of it to wait for. */
    fun arrived(context: Context): Int? =
        if (installed(context)) null else percent(context, PARTS.filter { it.needed() }).takeIf { it < 100 }

    /** How much of it is still to be fetched from the net. */
    fun toDownload(context: Context): Long =
        if (installed(context)) 0L
        else PARTS.filter { it.needed() }.sumOf { it.size - minOf(archive(context, it).length(), it.size) }

    /** The room on the disk that it still has to take. */
    fun missing(context: Context): Long =
        if (installed(context)) 0L
        else UNPACKED + toDownload(context)

    /**
     * Downloads and unpacks unless that is already done. An archive is unpacked and its checksum
     * taken while it still arrives, so little is left to do once it has. Nothing in it is used before
     * the checksum is found right. An interrupted download continues.
     */
    fun install(context: Context, step: (String) -> Unit) {
        val target = folder(context)
        // Before anything else: the logs of the last run are thrown away when the next one begins.
        val later = LATER.filter { !File(target, it.brings).exists() && asked(context, it) }
        if (target.isDirectory) dropOlder(target) else installBase(context, target, step)
        for (one in later) add(context, target, one, step)
    }

    private fun installBase(context: Context, target: File, step: (String) -> Unit) {
        val parts = PARTS.filter { it.needed() }
        val parent = target.parentFile!!
        // What a try that was cut off left half unpacked.
        val staging = File(parent, "staging")
        staging.deleteRecursively()

        // An older version stays until the new one is in place, unless only its room lets the new one in.
        val missing = missing(context)
        val free = StatFs(context.filesDir.path).availableBytes
        if (free < missing) {
            val older = older(target).sumOf { version -> version.walkTopDown().filter { it.isFile }.sumOf { it.length() } }
            if (free + older < missing) throw Explained(context.getString(R.string.error_space, context.size(missing - older)))
            dropOlder(target)
        }
        if (!staging.mkdirs()) throw IOException("Cannot create the runtime folder")

        fetch(context, parts, staging, step)
        if (!staging.renameTo(target)) throw IOException("Cannot move the runtime into place")
        for (part in parts) archive(context, part).delete()
        dropOlder(target)
    }

    /** Whether a program has ever asked for what [later] brings. */
    private fun asked(context: Context, later: Later): Boolean {
        val note = File(context.filesDir, "wanted-" + later.brings.substringAfterLast('/'))
        if (note.exists()) return true
        val logs = File(context.filesDir, "wine").listFiles { file -> file.extension == "log" }.orEmpty()
        val found = logs.any { log ->
            try {
                log.useLines(Charsets.ISO_8859_1) { lines -> lines.any { later.asked in it } }
            } catch (e: IOException) {
                false
            }
        }
        if (found) note.writeText("")
        return found
    }

    /** Fetches a part into a runtime that is already there. A game starts without it where that fails. */
    private fun add(context: Context, target: File, later: Later, step: (String) -> Unit) {
        val staging = File(target.parentFile, "staging")
        staging.deleteRecursively()
        if (StatFs(context.filesDir.path).availableBytes < later.room + later.part.size || !staging.mkdirs()) return
        try {
            fetch(context, listOf(later.part), staging, step)
            val into = File(target, later.brings)
            into.parentFile?.mkdirs()
            // In one step, so that the folder is there whole or not at all.
            if (!File(staging, later.brings).renameTo(into)) throw IOException("Cannot move ${later.brings} into place")
            archive(context, later.part).delete()
        } catch (e: IOException) {
            Log.w("WindowsRuntime", "could not add ${later.part.file}", e)
        } finally {
            staging.deleteRecursively()
        }
    }

    /** Downloads and unpacks [parts] into [staging], at once. */
    private fun fetch(context: Context, parts: List<Part>, staging: File, step: (String) -> Unit) {
        val workers = Executors.newFixedThreadPool(parts.size)
        try {
            val works = parts.map { part ->
                workers.submit { unpack(context, part, archive(context, part), staging) }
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
    }

    private fun older(target: File) = target.parentFile?.listFiles().orEmpty().filter { it.name != target.name && it.name != "staging" }

    private fun dropOlder(target: File) = older(target).forEach { it.deleteRecursively() }

    private fun unpack(context: Context, part: Part, archive: File, into: File) {
        val digest = MessageDigest.getInstance("SHA-256")
        Arrival(URL("$FROM/${part.file}"), archive, part.size).use { arrival ->
            val packed = BufferedInputStream(DigestInputStream(arrival, digest), 1 shl 18)
            val buffer = ByteArray(1 shl 16)
            try {
                ZstdInputStream(packed).use { files ->
                    untar(files, into)
                    // What follows the last file belongs to the checksum as well.
                    while (files.read(buffer) >= 0) Unit
                    while (packed.read(buffer) >= 0) Unit
                }
            } catch (e: IOException) {
                // Nothing wrong with the archive if it did not come through at all.
                arrival.failure?.let { throw it }
                archive.delete()
                throw Explained(context.getString(R.string.error_download), e)
            }
        }
        if (digest.digest().joinToString("") { "%02x".format(it) } != part.sha256) {
            archive.delete()
            throw Explained(context.getString(R.string.error_download))
        }
    }
}
