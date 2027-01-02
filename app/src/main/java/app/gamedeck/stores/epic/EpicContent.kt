package app.gamedeck.stores.epic

import android.content.Context
import app.gamedeck.ContentFile
import app.gamedeck.Language
import app.gamedeck.NotAvailableException
import app.gamedeck.Piece
import app.gamedeck.R
import app.gamedeck.stores.Bringer
import app.gamedeck.stores.Chunk
import app.gamedeck.stores.ChunkFetcher
import app.gamedeck.stores.ChunkPiece
import app.gamedeck.stores.LauncherKind
import app.gamedeck.stores.Store
import app.gamedeck.stores.StoreContent
import app.gamedeck.stores.StoreFiles
import app.gamedeck.stores.StoreHttp
import app.gamedeck.stores.StoreIds
import app.gamedeck.stores.StoreLibrary
import app.gamedeck.stores.StoreUnsupported
import org.json.JSONArray
import org.json.JSONObject
import java.io.File
import java.io.IOException
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.util.Locale
import java.util.concurrent.atomic.AtomicInteger

/** A game as Epic delivers it: the files of the build it lists as live for Windows. */
class EpicContent private constructor(
    override val files: List<ContentFile>,
    /** The sum of each whole file, by its path. */
    private val sums: Map<String, ByteArray>,
    private val about: JSONObject,
) : StoreContent {
    override fun bringer(): Bringer = ChunkFetcher()

    // A piece is a part of a chunk, of which Epic gives no sum of its own.
    override fun holds(piece: Piece, data: ByteArray) = false

    override val tellsPieces get() = false

    override fun whole(file: ContentFile, at: File): Boolean = sums[file.path]?.contentEquals(StoreFiles.sha1(at)) == true

    override fun note(context: Context, appId: Int) = StoreFiles.write(context, appId, about)

    companion object {
        private const val ASSETS = "https://launcher-public-service-prod06.ol.epicgames.com/launcher/api/public/assets/v2/platform/Windows"
        private const val CHUNK_MAGIC = 0xB1FE3AA2.toInt()

        fun load(context: Context, id: String): EpicContent {
            val game = StoreLibrary.about(context, StoreIds.number(context, Store.EPIC, id)) ?: throw NotAvailableException()
            val launcher = game.extra.takeIf { it.optBoolean("launcher") }?.optString("launcherKind")
            // EA's games are brought by EA's own launcher, which is put into Windows at the first start.
            if (launcher == LauncherKind.EA.name) return EpicContent(emptyList(), emptyMap(), JSONObject().put("launcher", launcher))
            // Also a list kept by an earlier version, which did not tell which launcher it is.
            if (launcher != null && launcher != LauncherKind.UBISOFT.name) throw StoreUnsupported(R.string.error_epic_launcher)
            val namespace = game.extra.getString("namespace")
            val language = Language.wrap(context).resources.configuration.locales[0]
            val files = LinkedHashMap<String, ContentFile>()
            val sums = HashMap<String, ByteArray>()
            val folders = HashMap<String, String>()

            /** Adds the files of one app's build, and gives its list and what Epic says of it. */
            fun add(app: String, item: String): Pair<JSONObject, EpicManifest> {
                val answer = StoreHttp.ask(
                    "$ASSETS/namespace/$namespace/catalogItem/$item/app/${StoreHttp.encode(app)}/label/Live",
                    EpicAccount.headers(context),
                )
                // No build for this account: what another launcher delivers, among others.
                if (answer.code == 404) throw NotAvailableException()
                if (answer.code != 200) throw IOException("HTTP ${answer.code}")
                val element = JSONObject(answer.text).getJSONArray("elements").getJSONObject(0)

                val sources = element.getJSONArray("manifests").let { all -> (0 until all.length()).map(all::getJSONObject) }
                    // This one is known to fail.
                    .sortedBy { "cloudflare.epicgamescdn.com" in it.getString("uri") }
                val manifest = manifest(sources, element.optString("hash"))
                val bases = sources.map { it.getString("uri").substringBeforeLast('/') }.distinct()

                val chunks = HashMap<String, Chunk>()
                fun chunk(name: String): Chunk = chunks.getOrPut(name) {
                    val part = manifest.chunks[name] ?: throw IOException("A chunk is missing from Epic's list")
                    val path = manifest.path(part)
                    val asked = AtomicInteger()
                    // Two tries at each address before the next one.
                    Chunk(name, part.size.toInt(), part.window, { "${bases[asked.getAndIncrement() / 2 % bases.size]}/$path" }, { unpack(it, part) })
                }

                for (entry in chosen(manifest.files, language)) {
                    val path = StoreFiles.safePath(entry.name, folders)
                    var offset = 0L
                    val pieces = entry.cuts.map { cut ->
                        val whole = chunk(cut.chunk)
                        // What names this part of this chunk, for an update to know it again.
                        val id = StoreFiles.sha1("${cut.chunk}:${cut.skip}:${cut.size}".toByteArray())
                        val packed = (whole.packed.toLong() * cut.size / maxOf(whole.size, 1)).toInt()
                        ChunkPiece(id, offset, packed, cut.size, whole, cut.skip).also { offset += cut.size }
                    }
                    files[path.lowercase()] = ContentFile(path, offset, pieces, StoreContent.NO_DEPOT)
                    sums[path] = entry.sum
                }
                return element to manifest
            }

            val (element, manifest) = add(id, game.extra.getString("item"))
            // The owned additions go into the game's folder, over it.
            val additions = game.extra.optJSONArray("dlc") ?: JSONArray()
            for (i in 0 until additions.length()) {
                val one = additions.getJSONObject(i)
                try {
                    add(one.getString("app"), one.getString("item"))
                } catch (e: NotAvailableException) {
                    // One without files of its own: the game has it already, and asks Epic whether it is owned.
                }
            }
            if (files.isEmpty()) throw NotAvailableException()

            val sidecar = element.optJSONObject("sidecar")?.optString("config").orEmpty()
            val about = JSONObject()
                .put("build", manifest.version).put("exe", manifest.launchExe).put("command", manifest.launchCommand)
                .put("prerequisites", JSONArray(manifest.prerequisites)).put("prerequisite", manifest.prerequisitePath)
                .put("prerequisiteArguments", manifest.prerequisiteArguments)
                .put("deployment", if (sidecar.isEmpty()) "" else runCatching { JSONObject(sidecar).optString("deploymentId") }.getOrDefault(""))
                .put("launcher", launcher.orEmpty())
            return EpicContent(files.values.toList(), sums, about)
        }

        /** The manifest from the first address that gives the right one. Those addresses take no sign-in. */
        private fun manifest(sources: List<JSONObject>, sum: String): EpicManifest {
            var last: IOException = IOException("Epic gave no address for the game")
            for (source in sources) {
                val query = source.optJSONArray("queryParams")?.let { all ->
                    (0 until all.length()).map(all::getJSONObject).joinToString("&") { "${it.getString("name")}=${it.getString("value")}" }
                }.orEmpty()
                try {
                    val data = StoreHttp.get(source.getString("uri") + if (query.isEmpty()) "" else "?$query")
                    if (sum.isNotEmpty() && !StoreFiles.hex(StoreFiles.sha1(data)).equals(sum, ignoreCase = true)) {
                        throw IOException("The list of files is damaged")
                    }
                    return EpicManifest.read(data)
                } catch (e: StoreUnsupported) {
                    throw e
                } catch (e: IOException) {
                    last = e
                }
            }
            throw last
        }

        /** What every player needs, and what is marked for the app's language. */
        private fun chosen(all: List<EpicManifest.Entry>, language: Locale): List<EpicManifest.Entry> {
            if (all.none { it.tags.isEmpty() }) return all
            val names = setOf(
                language.language, language.toLanguageTag().lowercase(), language.getDisplayLanguage(Locale.ENGLISH).lowercase(),
            )
            return all.filter { entry ->
                entry.tags.isEmpty() || entry.tags.any { it.lowercase() in names || it.substringBefore('-').lowercase() == language.language }
            }
        }

        private fun unpack(data: ByteArray, part: EpicManifest.Part): ByteArray {
            if (data.size < 41) throw IOException("A chunk is cut short")
            val head = ByteBuffer.wrap(data).order(ByteOrder.LITTLE_ENDIAN)
            if (head.getInt(0) != CHUNK_MAGIC) throw IOException("A chunk is damaged")
            val headerSize = head.getInt(8)
            val stored = data[40].toInt()
            if (stored and 2 != 0 || headerSize !in 41..data.size) throw IOException("A chunk cannot be read")
            val size = if (headerSize >= 66) head.getInt(62) else EpicManifest.WINDOW
            if (size !in 1..16 * EpicManifest.WINDOW) throw IOException("A chunk is damaged")
            val out = if (stored and 1 != 0) StoreFiles.inflate(data, headerSize, size) else data.copyOfRange(headerSize, data.size)
            if (!StoreFiles.sha1(out).contentEquals(part.sum)) throw IOException("A chunk is damaged")
            return out
        }
    }
}
