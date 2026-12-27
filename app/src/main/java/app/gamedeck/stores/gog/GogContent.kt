package app.gamedeck.stores.gog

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
import app.gamedeck.stores.StoreContent
import app.gamedeck.stores.StoreFiles
import app.gamedeck.stores.StoreHttp
import app.gamedeck.stores.StoreRefused
import app.gamedeck.stores.StoreUnsupported
import org.json.JSONArray
import org.json.JSONObject
import java.io.IOException
import java.util.Locale

/**
 * A game as GOG's content system describes it: the files of its Windows build in one language, with
 * the owned additions, and what it needs beside them.
 */
class GogContent private constructor(override val files: List<ContentFile>, private val about: JSONObject) : StoreContent {
    override fun bringer(): Bringer = ChunkFetcher()

    override fun holds(piece: Piece, data: ByteArray) =
        StoreFiles.md5(data, piece.size).contentEquals(piece.id.copyOf(MD5))

    override fun note(context: Context, appId: Int) = StoreFiles.write(context, appId, about)

    companion object {
        private const val SYSTEM = "https://content-system.gog.com"
        private const val CDN = "https://gog-cdn-fastly.gog.com/content-system/v2"
        private const val MD5 = 16

        /** Where GOG's setup files go, which are no part of the game. */
        const val SUPPORT = "__support"

        /** Microsoft's installers, which the runtime already has what they would bring, as with Steam's. */
        private val COVERED = listOf("MSVC", "DirectX", "dotNet", "XNA")

        fun load(context: Context, id: String): GogContent {
            val build = build(id)
            val manifest = zipped(build.getString("link"))
            val owned = owned(context)
            val products = manifest.getJSONArray("products").objects()
                .filter { it.getString("productId") == id || it.getString("productId") in owned }
            val language = Language.wrap(context).resources.configuration.locales[0].language
            val depots = chosen(manifest.getJSONArray("depots").objects(), products.map { it.getString("productId") }.toSet(), language)

            val files = LinkedHashMap<String, ContentFile>()
            val folders = HashMap<String, String>()
            val links = Links(context)
            fun add(items: JSONArray, support: String, address: (String) -> (() -> String), refused: (String) -> Unit) {
                for (item in items.objects()) {
                    if (item.optString("type") != "DepotFile") continue
                    val flags = item.optJSONArray("flags")
                    val setup = flags != null && (0 until flags.length()).any { flags.getString(it) == "support" }
                    val path = StoreFiles.safePath((if (setup) "$SUPPORT/$support/" else "") + item.getString("path").trimStart('/', '\\'), folders)
                    var offset = 0L
                    val pieces = item.optJSONArray("chunks").objects().map { chunk ->
                        val packedSum = chunk.getString("compressedMd5")
                        val sum = chunk.getString("md5")
                        val size = chunk.getInt("size")
                        val packed = chunk.getInt("compressedSize")
                        val whole = Chunk(packedSum, packed, size, address(packedSum), unpack = { data ->
                            if (StoreFiles.hex(StoreFiles.md5(data)) != packedSum) throw IOException("A chunk is damaged")
                            val out = StoreFiles.inflate(data, 0, size)
                            if (StoreFiles.hex(StoreFiles.md5(out)) != sum) throw IOException("A chunk is damaged")
                            out
                        }, refused = refused)
                        ChunkPiece(StoreFiles.unhex(sum).copyOf(20), offset, packed, size, whole, 0).also { offset += size }
                    }
                    files[path.lowercase()] = ContentFile(path, offset, pieces, StoreContent.NO_DEPOT)
                }
            }

            // A later depot wins a file of the same name, and additions come after the game.
            for (depot in depots.sortedBy { it.getString("productId") != id }) {
                val product = depot.getString("productId")
                val listed = zipped("$CDN/meta/${spread(depot.getString("manifest"))}").getJSONObject("depot").getJSONArray("items")
                add(listed, product, { sum -> { links.address(product, spread(sum)) } }) { links.refused(product) }
            }
            if (files.isEmpty()) throw NotAvailableException()
            val redist = dependencies(manifest, ::add)

            val about = JSONObject()
                .put("build", build.optString("build_id")).put("version", build.optString("version_name"))
                .put("scripts", manifest.optBoolean("scriptInterpreter"))
                .put("products", JSONArray(products.map { it.getString("productId") }))
                .put("redist", redist)
            return GogContent(files.values.toList(), about)
        }

        /** The newest build of the default branch. Those of the old kind are not taken. */
        private fun build(id: String): JSONObject {
            val builds = StoreHttp.json("$SYSTEM/products/$id/os/windows/builds?generation=2").optJSONArray("items").objects()
            return builds.firstOrNull { it.isNull("branch") && it.optInt("generation") == 2 }
                ?: throw if (builds.isEmpty()) NotAvailableException() else StoreUnsupported(R.string.error_gog_old)
        }

        private fun owned(context: Context): Set<String> {
            val all = StoreHttp.json("https://embed.gog.com/user/data/games", GogAccount.headers(context)).getJSONArray("owned")
            return (0 until all.length()).mapTo(HashSet()) { all.get(it).toString() }
        }

        private fun languages(depot: JSONObject): List<String> {
            val all = depot.optJSONArray("languages") ?: return listOf("*")
            return (0 until all.length()).map { all.getString(it) }
        }

        private fun speaks(depot: JSONObject, language: String) =
            languages(depot).any { it.substringBefore('-').equals(language, ignoreCase = true) }

        /** The depots of the owned [products], in the app's language where there is one, else in English. */
        private fun chosen(all: List<JSONObject>, products: Set<String>, language: String): List<JSONObject> {
            fun bits(depot: JSONObject) = depot.optJSONArray("osBitness")?.let { a -> (0 until a.length()).map(a::getString) }.orEmpty()
            val mine = all.filter { it.getString("productId") in products }
            return mine.groupBy { it.getString("productId") to it.optBoolean("isGogDepot") }.values.flatMap { group ->
                val wide = group.any { "64" in bits(it) }
                val fitting = group.filter { bits(it).isEmpty() || "64" in bits(it) || !wide }
                val (common, spoken) = fitting.partition { "*" in languages(it) }
                val own = spoken.filter { speaks(it, language) }
                    .ifEmpty { spoken.filter { speaks(it, Locale.ENGLISH.language) } }
                    .ifEmpty { spoken.take(1) }
                common + own
            }
        }

        /**
         * Adds what the build needs beside its own files: programs that run from the game's folder
         * and installers. Gives the installers that are to be run before the first start.
         */
        private fun dependencies(
            manifest: JSONObject,
            add: (JSONArray, String, (String) -> (() -> String), (String) -> Unit) -> Unit,
        ): JSONArray {
            val wanted = manifest.optJSONArray("dependencies")?.let { a -> (0 until a.length()).map(a::getString) }.orEmpty()
                .filter { name -> COVERED.none { name.startsWith(it, ignoreCase = true) } }
            val installers = JSONArray()
            if (wanted.isEmpty()) return installers
            val index = StoreHttp.json("$SYSTEM/dependencies/repository?generation=2")
            val repository = zipped(index.getString("repository_manifest")).getJSONArray("depots").objects()
            val store = StoreHttp.json("$SYSTEM/open_link?generation=2&_version=2&path=/dependencies/store/").getJSONArray("urls")
                .objects().sortedBy { it.optBoolean("fallback_only") }.first().getString("url").trimEnd('/')
            for (name in wanted) {
                val depot = repository.firstOrNull { it.getString("dependencyId") == name } ?: continue
                val items = zipped("$CDN/dependencies/meta/${spread(depot.getString("manifest"))}").getJSONObject("depot").getJSONArray("items")
                add(items, name, { sum -> { "$store/${spread(sum)}" } }) {}
                val program = depot.optJSONObject("executable") ?: continue
                val path = program.optString("path").replace('\\', '/')
                if (path.startsWith("__redist/")) {
                    installers.put(JSONObject().put("path", path).put("arguments", program.optString("arguments")))
                }
            }
            return installers
        }

        /** How GOG's servers lay out files by their sums. */
        private fun spread(sum: String) = if ('/' in sum) sum else "${sum.substring(0, 2)}/${sum.substring(2, 4)}/$sum"

        private fun zipped(address: String) = JSONObject(String(StoreHttp.inflate(StoreHttp.get(address))))

        private fun JSONArray?.objects(): List<JSONObject> = if (this == null) emptyList() else (0 until length()).map(::getJSONObject)
    }

    /**
     * The addresses that a product's chunks are fetched from. They count for a while only, and carry
     * what lets one in: never logged.
     */
    private class Links(private val context: Context) {
        private val known = HashMap<String, JSONObject>()
        private var renewals = 0

        @Synchronized
        fun address(product: String, chunk: String): String {
            val link = known.getOrPut(product) {
                val reply = StoreHttp.json(
                    "$SYSTEM/products/$product/secure_link?_version=2&generation=2&path=/", GogAccount.headers(context),
                )
                reply.getJSONArray("urls").objects()
                    .sortedWith(compareBy<JSONObject> { it.optBoolean("fallback_only") }.thenByDescending { it.optInt("priority") })
                    .firstOrNull() ?: throw StoreRefused()
            }
            val parameters = link.getJSONObject("parameters")
            var address = link.getString("url_format")
            val whole = parameters.has("path")
            for (name in parameters.keys()) {
                var value = parameters.get(name).toString()
                if (name == "path") value = value.trimEnd('/') + "/" + chunk
                address = address.replace("{$name}", value)
            }
            // Without a path among its parameters the chunk's goes before the query.
            if (!whole) {
                val query = address.substringAfter('?', "")
                address = address.substringBefore('?').trimEnd('/') + "/" + chunk + if (query.isEmpty()) "" else "?$query"
            }
            return address
        }

        @Synchronized
        fun refused(product: String) {
            if (++renewals > MOST_RENEWALS) throw StoreRefused()
            known.remove(product)
        }

        private fun JSONArray.objects() = (0 until length()).map(::getJSONObject)

        private companion object {
            const val MOST_RENEWALS = 200
        }
    }
}
