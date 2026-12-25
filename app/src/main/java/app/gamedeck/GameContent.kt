package app.gamedeck

import app.gamedeck.play.LaunchOption
import `in`.dragonbra.javasteam.enums.EResult
import `in`.dragonbra.javasteam.steam.cdn.Client
import `in`.dragonbra.javasteam.steam.cdn.DepotChunk
import `in`.dragonbra.javasteam.steam.cdn.Server
import `in`.dragonbra.javasteam.steam.handlers.steamapps.PICSProductInfo
import `in`.dragonbra.javasteam.steam.handlers.steamapps.PICSRequest
import `in`.dragonbra.javasteam.types.ChunkData
import `in`.dragonbra.javasteam.types.FileData
import `in`.dragonbra.javasteam.types.KeyValue
import `in`.dragonbra.javasteam.util.SteamKitWebRequestException
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.async
import kotlinx.coroutines.delay
import java.io.Closeable
import java.io.IOException
import java.util.concurrent.ConcurrentHashMap
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicInteger

/** One file of a game and the depot it comes from. [path] uses forward slashes. */
class ContentFile(val path: String, val data: FileData, val depot: Depot) {
    val size: Long get() = data.totalSize
}

class Depot(val id: Int, val appId: Int, val key: ByteArray)

/** The account has nothing to download for this game. */
class NotAvailableException : IOException("No downloadable content")

/** The files of the Windows version of a game, and their pieces from Steam's content servers. */
class GameContent(private val link: SteamLink, private val scope: CoroutineScope) : Closeable {
    private val cdn = Client(link.steam)
    private var servers = emptyList<Server>()
    private val next = AtomicInteger()
    private val tokens = ConcurrentHashMap<String, String>()

    suspend fun files(appId: Int): List<ContentFile> {
        val depots = section(appId, "depots") ?: throw NotAvailableException()
        val windows = depots.children.filter { it.name?.toIntOrNull() != null && forWindows(it) }
        val arch = if (windows.any { setting(it, "osarch") == "64" }) "64" else "32"

        servers = link.content.getServersForSteamPipe(link.cellId, 20, scope).await()
            .filter { (it.type == "CDN" || it.type == "SteamCache") && (it.allowedAppIds.isEmpty() || appId in it.allowedAppIds) }
            .sortedBy { it.weightedLoad }
        if (servers.isEmpty()) throw IOException("No content servers")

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
            val manifest = retry { server ->
                cdn.downloadManifest(id, manifestId, code.toULong(), server, depot.key, cdnAuthToken = tokens[server.host])
            }
            for (data in manifest.files) {
                if (data.flags.any { it.name == "Directory" } || !data.linkTarget.isNullOrEmpty()) continue
                val path = safePath(data.fileName, folders)
                files[path.lowercase()] = ContentFile(path, data, depot)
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

    /** Downloads, decrypts and unpacks [chunk]; the result matches the checksum in the manifest. */
    suspend fun chunk(depot: Depot, chunk: ChunkData): ByteArray = retry { server ->
        val packed = ByteArray(chunk.compressedLength)
        try {
            cdn.downloadDepotChunk(depot.id, chunk, server, packed, depot.key, cdnAuthToken = tokens[server.host])
        } catch (e: SteamKitWebRequestException) {
            if (e.statusCode == 403) authorise(depot, server)
            throw e
        }
        val data = ByteArray(chunk.uncompressedLength)
        DepotChunk.process(chunk, packed, data, depot.key)
        data
    }

    private suspend fun authorise(depot: Depot, server: Server) {
        val host = server.host ?: return
        val reply = scope.async { link.content.getCDNAuthToken(depot.appId, depot.id, host, this).await() }.await()
        if (reply.result == EResult.OK) tokens[host] = reply.token
    }

    /** Tries one server after another, so one bad server does not fail the download. */
    private suspend fun <T> retry(block: suspend (Server) -> T): T {
        var attempt = 0
        while (true) {
            val server = servers[Math.floorMod(next.get(), servers.size)]
            try {
                return block(server)
            } catch (e: IOException) {
                if (++attempt >= ATTEMPTS) throw e
                next.incrementAndGet()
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

        /**
         * The app whose depots are Microsoft's installers, the same few for all games. Steam runs them
         * on a PC once; here the runtime has what they would install.
         */
        private const val SHARED_INSTALLERS = 228980

        /** Where Steam puts these installers in a game's folder, and developers their own copies. */
        const val INSTALLERS = "_commonredist/"
    }
}
