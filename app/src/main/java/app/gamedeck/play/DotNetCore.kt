package app.gamedeck.play

import org.json.JSONException
import org.json.JSONObject
import java.io.File
import java.io.IOException
import java.io.RandomAccessFile

/**
 * Programs of .NET Core and of .NET 5 and later. Their file for Windows is a small native host, which
 * starts the engine of .NET, brought along or installed, with the library of the same name. Deviant's
 * engine does not stand for that one yet, and it must not run in its place.
 */
object DotNetCore {
    /** What the host of a single-file program has behind the place of its bundle in the file. */
    private val BUNDLE = intArrayOf(
        0x8b, 0x12, 0x02, 0xb9, 0x6a, 0x61, 0x20, 0x38, 0x72, 0x7b, 0x93, 0x02, 0x14, 0xd7, 0xa0, 0x32,
        0x13, 0xf5, 0xb9, 0xe6, 0xef, 0xae, 0x33, 0x18, 0xee, 0x3b, 0x2d, 0xce, 0x24, 0xb3, 0x6a, 0xae,
    ).map { it.toByte() }.toByteArray()

    /** How far into a program its host is looked through. One with the engine inside is some megabytes long. */
    private const val SEARCHED = 16L shl 20
    private const val PIECE = 1 shl 20

    /** What a [program] of .NET needs, as a report says it, or null for any other program. */
    fun needs(program: File): String? {
        val folder = program.parentFile ?: return null
        val settings = Unity.find(folder, program.nameWithoutExtension + ".runtimeconfig.json")
        if (settings != null) return ".NET" + frameworks(settings)
        // The engine beside the program, whatever starts it.
        if (Unity.find(folder, "coreclr.dll") != null) return ".NET, brought along"
        return if (bundled(program)) ".NET in a single file" else null
    }

    /** What the settings that lie beside a program ask for: ": name version, ..." as far as they can be read. */
    private fun frameworks(settings: File): String = try {
        val options = JSONObject(settings.readText().removePrefix("\uFEFF")).getJSONObject("runtimeOptions")
        // A program that brings the engine along names what it brought, any other what it wants installed.
        val own = options.optJSONArray("includedFrameworks")
        val wanted = own ?: options.optJSONArray("frameworks")
        val all = if (wanted == null) listOfNotNull(options.optJSONObject("framework")) else (0 until wanted.length()).mapNotNull { wanted.optJSONObject(it) }
        val names = all.joinToString { "${it.optString("name")} ${it.optString("version")}" }
        listOf(options.optString("tfm"), names, if (own != null) "brought along" else "to be installed")
            .filter { it.isNotBlank() }.joinToString(prefix = ": ")
    } catch (e: IOException) {
        ""
    } catch (e: JSONException) {
        ""
    }

    /** Whether the file is a host with the program's libraries behind it. An empty host has no place for them. */
    private fun bundled(program: File): Boolean = try {
        RandomAccessFile(program, "r").use { file ->
            val end = minOf(file.length(), SEARCHED)
            // The eight bytes of the place and the signature stay together from one piece to the next.
            val over = 8 + BUNDLE.size - 1
            val bytes = ByteArray(PIECE + over)
            var at = 0L
            var found = false
            while (!found && at < end) {
                file.seek(at)
                val length = minOf(bytes.size.toLong(), file.length() - at).toInt()
                file.readFully(bytes, 0, length)
                for (n in 8..length - BUNDLE.size) {
                    if (bytes[n] != BUNDLE[0] || !BUNDLE.indices.all { bytes[n + it] == BUNDLE[it] }) continue
                    if ((n - 8 until n).any { bytes[it] != 0.toByte() }) found = true
                }
                at += PIECE
            }
            found
        }
    } catch (e: IOException) {
        false
    }
}
