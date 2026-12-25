package app.gamedeck

import android.content.Context
import android.os.StatFs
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
    private const val NAME = "amphora-wine-11.0-ef4ea8d32f17-fex-89de358-gfx-cd3206e7-armv8-opt-legacy-6d10218e"
    private const val URL_ = "https://github.com/Strebulaev-Sergey-JR/GameDeck/releases/download/$NAME/$NAME.tar.xz"
    private const val SHA256 = "da9c2655b4dd58352be449ee7230217762793f964f601d620762aacee978bd7e"
    private const val SIZE = 90_271_888L
    private const val UNPACKED = 606_608_622L

    fun folder(context: Context) = File(context.filesDir, "runtime/$NAME")

    fun installed(context: Context) = folder(context).isDirectory

    /** Downloads and unpacks unless that is already done. An interrupted download continues. */
    fun install(context: Context, step: (String) -> Unit) {
        val target = folder(context)
        if (target.isDirectory) return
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
            untar(it, staging, Phone.unusedTranslators)
        }
        if (!staging.renameTo(target)) throw IOException("Cannot move the runtime into place")
        archive.delete()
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
