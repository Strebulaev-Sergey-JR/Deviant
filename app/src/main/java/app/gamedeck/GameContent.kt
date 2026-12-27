package app.gamedeck

import app.gamedeck.play.LaunchOption
import app.gamedeck.stores.ContentSource
import `in`.dragonbra.javasteam.enums.EResult
import `in`.dragonbra.javasteam.steam.cdn.Client
import `in`.dragonbra.javasteam.steam.cdn.Server
import `in`.dragonbra.javasteam.steam.handlers.steamapps.PICSProductInfo
import `in`.dragonbra.javasteam.steam.handlers.steamapps.PICSRequest
import `in`.dragonbra.javasteam.types.KeyValue
import `in`.dragonbra.javasteam.util.SteamKitWebRequestException
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.delay
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.withTimeoutOrNull
import java.io.Closeable
import java.io.IOException
import java.util.concurrent.TimeUnit

/** One file of a game, what it is cut into and the depot it comes from. [path] uses forward slashes. */
class ContentFile(val path: String, val size: Long, val pieces: List<Piece>, val depot: Depot)

class Depot(val id: Int, val appId: Int, val key: ByteArray)

/** The account has nothing to download for this game. */
class NotAvailableException : IOException("No downloadable content")

/** What Steam knows of the Windows version of a game: its files, and where their pieces are. */
class GameContent(private val link: SteamLink, private val scope: CoroutineScope) : Closeable, ContentSource {
    private val cdn = Client(link.steam)

    /** The servers to fetch from, the least busy first. Known once [files] are. */
    var sources = emptyList<Source>()
        private set

    suspend fun files(appId: Int): List<ContentFile> {
        val depots = section(appId, "depots") ?: throw NotAvailableException()
        val windows = depots.children.filter { it.name?.toIntOrNull() != null && forWindows(it) }
        val arch = if (windows.any { setting(it, "osarch") == "64" }) "64" else "32"

        sources = link.content.getServersForSteamPipe(link.cellId, 20, scope).await()
            .filter { (it.type == "CDN" || it.type == "SteamCache") && !it.useAsProxy && (it.allowedAppIds.isEmpty() || appId in it.allowedAppIds) }
            .sortedBy { it.weightedLoad }
            .mapNotNull { server -> (server.vHost ?: server.host)?.let { Source(it, server.host ?: it) } }
            .distinctBy { it.host }
        if (sources.isEmpty()) throw IOException("No content servers")

        // A later depot wins a file of the same name, and Windows ignores case.
        val files = LinkedHashMap<String, ContentFile>()
        val folders = HashMap<String, String>()
        for (node in windows) {
            if (setting(node, "osarch").let { it.isNotEmpty() && it != arch }) continue
            val id = node.name!!.toInt()
            val (owner, manifestId) = manifest(appId, id) ?: continue
            val reply = link.apps.getDepotDecryptionKey(id, owner).toFuture().get(30, TimeUnit.SECONDS)
            // Refused means content the account does not own, such as an add-on.
            if (reply.result != EResult.OK) continue
            val depot = Depot(id, owner, reply.depotKey)
            val code = link.content.getManifestRequestCode(id, owner, manifestId, "public", null, scope).await()
            val manifest = retry { source ->
                try {
                    // Android lets an app talk to nobody without encryption, and all of them can do with it.
                    val server = Server.fromHostAndPort(source.host, 443)
                    cdn.downloadManifest(id, manifestId, code.toULong(), server, depot.key, cdnAuthToken = source.passes[id])
                } catch (e: SteamKitWebRequestException) {
                    if (e.statusCode == 403) askPass(source, depot)?.let { source.passes[id] = it }
                    throw e
                }
            }
            for (data in manifest.files) {
                if (data.flags.any { it.name == "Directory" } || !data.linkTarget.isNullOrEmpty()) continue
                val path = safePath(data.fileName, folders)
                val pieces = data.chunks.map { Piece(it.chunkID!!, it.offset, it.compressedLength, it.uncompressedLength, it.checksum) }
                files[path.lowercase()] = ContentFile(path, data.totalSize, pieces, depot)
            }
        }
        files.keys.removeAll { it.startsWith(INSTALLERS) }
        if (files.isEmpty()) throw NotAvailableException()
        return files.values.toList()
    }

    /** Whether Steam lists the game as protected by Valve's anti-cheat. Call after [files]. */
    fun valveAntiCheat(appId: Int): Boolean =
        section(appId, "common")?.get("category")?.get("category_8")?.value == "1"

    /** How Steam starts the game, as its developer listed it. Call after [files]. */
    fun launchOptions(appId: Int): List<LaunchOption> =
        section(appId, "config")?.get("launch")?.children.orEmpty().mapNotNull { node ->
            val program = node["executable"].value?.replace('\\', '/') ?: return@mapNotNull null
            fun config(name: String) = node["config"][name].value.orEmpty()
            LaunchOption(
                program,
                node["arguments"].value.orEmpty(),
                node["workingdir"].value.orEmpty().replace('\\', '/'),
                node["type"].value.orEmpty(),
                config("oslist"),
                config("osarch"),
                config("betakey"),
                node["description"].value.orEmpty(),
            )
        }

    override fun bringer() = Fetcher(sources, ::pass)

    override fun holds(piece: Piece, data: ByteArray) = Unpacker.checksum(data, piece.size) == piece.checksum

    /** What [source] wants to see before it hands out [depot], or null if Steam gives none. */
    fun pass(source: Source, depot: Depot): String? = runBlocking { askPass(source, depot) }

    private suspend fun askPass(source: Source, depot: Depot): String? = withTimeoutOrNull(PASS_TIMEOUT) {
        val reply = link.content.getCDNAuthToken(depot.appId, depot.id, source.name, scope).await()
        reply.token.takeIf { reply.result == EResult.OK }
    }

    /** Tries one server after another, so one bad server does not fail the download. */
    private suspend fun <T> retry(block: suspend (Source) -> T): T {
        var attempt = 0
        while (true) {
            val source = sources.minByOrNull { it.failures.get() }!!
            try {
                return block(source)
            } catch (e: IOException) {
                source.failures.incrementAndGet()
                if (++attempt >= ATTEMPTS) throw e
                delay(attempt * 500L)
            }
        }
    }

    private fun product(appId: Int): PICSProductInfo? {
        val token = link.apps.picsGetAccessTokens(appId).toFuture().get(30, TimeUnit.SECONDS).appTokens[appId] ?: 0L
        return link.apps.picsGetProductInfo(PICSRequest(appId, token)).toFuture().get(30, TimeUnit.SECONDS)
            .results.firstNotNullOfOrNull { it.apps[appId] }
    }

    private val products = HashMap<Int, PICSProductInfo?>()

    /** A part of what Steam lists about an app. */
    fun section(appId: Int, name: String): KeyValue? =
        products.getOrPut(appId) { product(appId) }?.keyValues?.children?.firstOrNull { it.name == name }

    private fun setting(depot: KeyValue, name: String): String = depot["config"][name].value.orEmpty()

    private fun forWindows(depot: KeyValue): Boolean {
        val os = setting(depot, "oslist")
        val language = setting(depot, "language")
        return (os.isEmpty() || "windows" in os.split(",")) &&
            (language.isEmpty() || language == "english") &&
            setting(depot, "lowviolence") != "1"
    }

    /** The app a depot belongs to and the current version of its file list. */
    private fun manifest(appId: Int, depotId: Int, followed: Boolean = false): Pair<Int, Long>? {
        val node = section(appId, "depots")?.get(depotId.toString()) ?: return null
        val gid = node["manifests"]["public"]["gid"].value?.toLongOrNull()
        if (gid != null) return appId to gid
        val other = node["depotfromapp"].value?.toIntOrNull() ?: return null
        return if (followed || other == appId || other == SHARED_INSTALLERS) null else manifest(other, depotId, followed = true)
    }

    /** Names come from the network, so none may leave the game's folder. */
    private fun safePath(name: String, folders: MutableMap<String, String>): String {
        val parts = name.replace('\\', '/').split('/').filter { it.isNotEmpty() }
        if (parts.isEmpty() || parts.any { it == ".." || it == "." || '\u0000' in it }) {
            throw IOException("Unsafe file name")
        }
        var path = ""
        for (part in parts.dropLast(1)) {
            val joined = if (path.isEmpty()) part else "$path/$part"
            path = folders.getOrPut(joined.lowercase()) { joined }
        }
        return if (path.isEmpty()) parts.last() else "$path/${parts.last()}"
    }

    override fun close() = cdn.close()

    companion object {
        private const val ATTEMPTS = 6
        private const val PASS_TIMEOUT = 20_000L

        /**
         * The app whose depots are Microsoft's installers, the same few for all games. Steam runs them
         * on a PC once; here the runtime has what they would install.
         */
        private const val SHARED_INSTALLERS = 228980

        /** Where Steam puts these installers in a game's folder, and developers their own copies. */
        const val INSTALLERS = "_commonredist/"
    }
}
