package app.gamedeck.stores

import android.content.Context
import org.json.JSONObject
import java.io.File
import java.io.IOException
import java.security.MessageDigest
import java.util.zip.DataFormatException
import java.util.zip.Inflater

/** Names, sums and notes that both stores' games need. */
object StoreFiles {
    /**
     * Names come from the network, so none may leave the game's folder. Folders are spelled as they
     * were first seen: Windows ignores case, and two spellings would be two folders here.
     */
    fun safePath(name: String, folders: MutableMap<String, String>): String {
        val parts = name.replace('\\', '/').split('/').filter { it.isNotEmpty() && it != "." }
        if (parts.isEmpty() || parts.any { it == ".." || '\u0000' in it || ':' in it }) throw IOException("Unsafe file name")
        var path = ""
        for (part in parts.dropLast(1)) {
            val joined = if (path.isEmpty()) part else "$path/$part"
            path = folders.getOrPut(joined.lowercase()) { joined }
        }
        return if (path.isEmpty()) parts.last() else "$path/${parts.last()}"
    }

    fun hex(bytes: ByteArray) = bytes.joinToString("") { "%02x".format(it) }

    fun unhex(text: String): ByteArray {
        if (text.length % 2 != 0) throw IOException("Not a sum")
        return ByteArray(text.length / 2) {
            ((Character.digit(text[it * 2], 16) shl 4) or Character.digit(text[it * 2 + 1], 16)).toByte()
        }
    }

    fun md5(data: ByteArray, length: Int = data.size): ByteArray =
        MessageDigest.getInstance("MD5").apply { update(data, 0, length) }.digest()

    fun sha1(data: ByteArray, offset: Int = 0, length: Int = data.size - offset): ByteArray =
        MessageDigest.getInstance("SHA-1").apply { update(data, offset, length) }.digest()

    fun sha1(file: File): ByteArray {
        val sum = MessageDigest.getInstance("SHA-1")
        val buffer = ByteArray(1 shl 16)
        file.inputStream().use {
            while (true) {
                if (Thread.interrupted()) throw InterruptedException()
                val count = it.read(buffer)
                if (count < 0) break
                sum.update(buffer, 0, count)
            }
        }
        return sum.digest()
    }

    /** Unpacks a zlib stream of which [size] bytes are to come out, into just as much memory. */
    fun inflate(data: ByteArray, from: Int, size: Int): ByteArray {
        val out = ByteArray(size)
        val inflater = Inflater()
        try {
            inflater.setInput(data, from, data.size - from)
            var done = 0
            while (done < size) {
                val count = inflater.inflate(out, done, size - done)
                if (count == 0 && (inflater.finished() || inflater.needsInput() || inflater.needsDictionary())) break
                done += count
            }
            if (done != size) throw IOException("A chunk is damaged")
        } catch (e: DataFormatException) {
            throw IOException("A chunk is damaged")
        } finally {
            inflater.end()
        }
        return out
    }

    /** What a start needs to know of a game of Epic or GOG, kept beside its files. */
    private fun note(context: Context, appId: Int) = File(context.filesDir, "games/$appId.store")

    fun read(context: Context, appId: Int): JSONObject = try {
        JSONObject(note(context, appId).readText())
    } catch (e: Exception) {
        JSONObject()
    }

    fun write(context: Context, appId: Int, facts: JSONObject) {
        note(context, appId).apply { parentFile?.mkdirs() }.writeText(facts.toString())
    }
}
