package app.gamedeck.stores.epic

import app.gamedeck.R
import app.gamedeck.stores.StoreFiles
import app.gamedeck.stores.StoreUnsupported
import org.json.JSONObject
import java.io.IOException
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.util.Base64
import java.util.Locale

/**
 * What Epic's manifest says of one build of a game: its files, the chunks they are cut from, and how
 * it is started. There is a binary kind and, for old builds, one written in JSON.
 */
class EpicManifest(
    val level: Int,
    val version: String,
    val launchExe: String,
    val launchCommand: String,
    val prerequisites: List<String>,
    val prerequisitePath: String,
    val prerequisiteArguments: String,
    val chunks: Map<String, Part>,
    val files: List<Entry>,
) {
    /** A chunk on the servers: [name] is its number as 32 digits, [window] its size once unpacked. */
    class Part(val name: String, val hash: Long, val sum: ByteArray, val group: Int, val window: Int, val size: Long)

    /** [size] bytes of a chunk, from [skip] on. */
    class Cut(val chunk: String, val skip: Int, val size: Int)

    class Entry(val name: String, val sum: ByteArray, val tags: List<String>, val cuts: List<Cut>)

    /** Where a chunk lies, under the address the manifest itself came from. */
    fun path(part: Part): String {
        if (level >= 22) {
            val hash = ByteBuffer.allocate(8).order(ByteOrder.LITTLE_ENDIAN).putLong(part.hash).array()
            val number = ByteBuffer.allocate(16).order(ByteOrder.LITTLE_ENDIAN)
            part.name.chunked(8).forEach { number.putInt(it.toLong(16).toInt()) }
            val safe = Base64.getUrlEncoder().withoutPadding()
            return "ChunksV5/plain/%02d/%s_%s.chunk".format(Locale.ROOT, part.group, safe.encodeToString(hash), safe.encodeToString(number.array()))
        }
        val folder = when {
            level >= 15 -> "ChunksV4"
            level >= 6 -> "ChunksV3"
            level >= 3 -> "ChunksV2"
            else -> "Chunks"
        }
        return "%s/%02d/%016X_%s.chunk".format(Locale.ROOT, folder, part.group, part.hash, part.name)
    }

    companion object {
        private const val MAGIC = 0x44BEC00C
        const val WINDOW = 1 shl 20

        fun read(data: ByteArray): EpicManifest = try {
            if (data.firstOrNull() == '{'.code.toByte()) json(JSONObject(String(data))) else binary(data)
        } catch (e: IOException) {
            throw e
        } catch (e: Exception) {
            // Numbers that lead out of the data, or a field that is not there.
            throw IOException("Epic's list of the game's files cannot be read", e)
        }

        private fun ByteBuffer.bytes(count: Int) = ByteArray(count).also { get(it) }

        private fun ByteBuffer.words(): String {
            val length = int
            if (length == 0) return ""
            return if (length > 0) String(bytes(length), 0, length - 1, Charsets.US_ASCII)
            else String(bytes(-length * 2), 0, -length * 2 - 2, Charsets.UTF_16LE)
        }

        private fun ByteBuffer.number() = "%08X%08X%08X%08X".format(Locale.ROOT, int, int, int, int)

        private fun <T> ByteBuffer.list(one: () -> T): List<T> {
            val count = int
            require(count in 0..remaining())
            return List(count) { one() }
        }

        /** Each part of the body says how long it is, so that newer fields can be passed over. */
        private fun <T> ByteBuffer.section(read: () -> T): T {
            val start = position()
            val size = int
            return read().also { position(start + size) }
        }

        private fun binary(data: ByteArray): EpicManifest {
            val head = ByteBuffer.wrap(data).order(ByteOrder.LITTLE_ENDIAN)
            require(head.int == MAGIC)
            val headerSize = head.int
            val size = head.int
            head.int
            val sum = head.bytes(20)
            val stored = head.get().toInt()
            if (stored and 2 != 0) throw StoreUnsupported(R.string.error_epic_encrypted)
            val whole = if (stored and 1 != 0) StoreFiles.inflate(data, headerSize, size) else data.copyOfRange(headerSize, data.size)
            if (!StoreFiles.sha1(whole).contentEquals(sum)) throw IOException("Epic's list of the game's files is damaged")
            val body = ByteBuffer.wrap(whole).order(ByteOrder.LITTLE_ENDIAN)

            var level = 0
            var version = ""
            var exe = ""
            var command = ""
            var prerequisites = emptyList<String>()
            var path = ""
            var arguments = ""
            body.section<Unit> {
                body.get()
                level = body.int
                body.get()
                body.int
                body.words()
                version = body.words()
                exe = body.words()
                command = body.words()
                prerequisites = body.list { body.words() }
                body.words()
                path = body.words()
                arguments = body.words()
            }

            val chunks = body.section {
                body.get()
                val count = body.int
                require(count in 0..body.remaining() / 16)
                val names = List(count) { body.number() }
                val hashes = LongArray(count) { body.long }
                val sums = List(count) { body.bytes(20) }
                val groups = IntArray(count) { body.get().toInt() and 0xff }
                val windows = IntArray(count) { body.int }
                val sizes = LongArray(count) { body.long }
                if (level >= 22 && List(count) { body.bytes(16) }.any { key -> key.any { it != 0.toByte() } }) {
                    throw StoreUnsupported(R.string.error_epic_encrypted)
                }
                (0 until count).associate { names[it] to Part(names[it], hashes[it], sums[it], groups[it], windows[it], sizes[it]) }
            }

            val files = body.section {
                val kind = body.get().toInt()
                val count = body.int
                require(count in 0..body.remaining() / 4)
                val names = List(count) { body.words() }
                repeat(count) { body.words() }
                val sums = List(count) { body.bytes(20) }
                repeat(count) { body.get() }
                val tags = List(count) { body.list { body.words() } }
                val cuts = List(count) {
                    body.list {
                        val start = body.position()
                        val length = body.int
                        val chunk = body.number()
                        val cut = Cut(chunk, body.int, body.int)
                        body.position(start + length)
                        cut
                    }
                }
                require(kind >= 0)
                List(count) { Entry(names[it], sums[it], tags[it], cuts[it]) }
            }
            return EpicManifest(level, version, exe, command, prerequisites, path, arguments, chunks, files)
        }

        /** A number written as three digits for each of its bytes, the lowest first. */
        private fun blob(words: String) = words.chunked(3).map { it.toInt().toByte() }.toByteArray()

        private fun value(words: String) = blob(words).foldRight(0L) { byte, above -> (above shl 8) or (byte.toLong() and 0xff) }

        private fun json(all: JSONObject): EpicManifest {
            val sizes = all.getJSONObject("ChunkFilesizeList")
            val hashes = all.getJSONObject("ChunkHashList")
            val sums = all.getJSONObject("ChunkShaList")
            val groups = all.getJSONObject("DataGroupList")
            val chunks = sizes.keys().asSequence().associateWith { name ->
                Part(
                    name.uppercase(), value(hashes.getString(name)), StoreFiles.unhex(sums.getString(name)),
                    value(groups.getString(name)).toInt(), WINDOW, value(sizes.getString(name)),
                )
            }.mapKeys { it.key.uppercase() }
            val list = all.getJSONArray("FileManifestList")
            val files = (0 until list.length()).map(list::getJSONObject).map { file ->
                val parts = file.getJSONArray("FileChunkParts")
                val tags = file.optJSONArray("InstallTags")
                Entry(
                    file.getString("Filename"), blob(file.getString("FileHash")),
                    tags?.let { (0 until it.length()).map(it::getString) }.orEmpty(),
                    (0 until parts.length()).map(parts::getJSONObject).map {
                        Cut(it.getString("Guid").uppercase(), value(it.getString("Offset")).toInt(), value(it.getString("Size")).toInt())
                    },
                )
            }
            val before = all.optJSONArray("PrereqIds")
            return EpicManifest(
                if (all.has("ManifestFileVersion")) value(all.getString("ManifestFileVersion")).toInt() else 13,
                all.optString("BuildVersionString"), all.optString("LaunchExeString"), all.optString("LaunchCommand"),
                before?.let { (0 until it.length()).map(it::getString) }.orEmpty(),
                all.optString("PrereqPath"), all.optString("PrereqArgs"), chunks, files,
            )
        }
    }
}
