package app.gamedeck.play

import android.content.Context
import app.gamedeck.GameContent
import app.gamedeck.SteamLink
import app.gamedeck.light.Addition
import app.gamedeck.light.Licence
import app.gamedeck.light.Needs
import app.gamedeck.light.SaveRule
import `in`.dragonbra.javasteam.enums.EResult
import `in`.dragonbra.javasteam.enums.EUniverse
import `in`.dragonbra.javasteam.steam.handlers.steamapps.PICSRequest
import `in`.dragonbra.javasteam.types.KeyValue
import `in`.dragonbra.javasteam.util.KeyDictionary
import org.json.JSONArray
import org.json.JSONObject
import java.io.File
import java.io.IOException
import java.security.KeyFactory
import java.security.spec.X509EncodedKeySpec

/**
 * What Steam says of a game, kept from the time of its download, so that a start has nothing to
 * wait for and works without a network.
 */
class SteamFacts private constructor(private val saved: JSONObject) {
    /** [parts] are the pieces of the game that belong to it alone; [apart]: its files are not among the game's at all. */
    private class Extra(val id: Int, val name: String, val parts: Set<Int>, val apart: Boolean)

    val build get() = saved.optInt("build")
    val languages get() = saved.strings("languages")
    val withOthers get() = Needs.withOthers(saved.numbers("categories"))

    /** Whether players can add things to the game through Steam's workshop. */
    val workshop get() = WORKSHOP in saved.numbers("categories")

    /** How much the game may keep in Steam's cloud, in bytes and in files, or 0. */
    val room get() = saved.optLong("room")
    val mostSaves get() = saved.optInt("saves")
    val rules get() = saved.strings("rules").mapNotNull(SaveRule::read)

    /** The pieces that were downloaded. */
    val parts get() = saved.numbers("parts")

    private val extras get() = (saved.optJSONArray("extras") ?: JSONArray()).let { all ->
        (0 until all.length()).map(all::getJSONObject).map { Extra(it.getInt("id"), it.optString("name"), it.numbers("parts").toSet(), it.optBoolean("apart")) }
    }

    /** What there is to buy for the game, of which the account owns [owned]. */
    fun additions(owned: Set<Int>): List<Addition> {
        val here = parts.toSet()
        return extras.map { one ->
            val mine = one.id in owned
            // Those for other systems are listed too, so one that is here is enough. An older download did
            // not write down its pieces, but took all that the account had.
            Addition(one.id, one.name, mine, mine && !one.apart && (here.isEmpty() || one.parts.isEmpty() || one.parts.any { it in here }))
        }
    }

    companion object {
        /** Steam's numbers for a game that has a workshop, and for its cloud's rules on Windows. */
        private const val WORKSHOP = 30
        private const val WINDOWS = "windows"
        private const val MOST_EXTRAS = 400

        private fun file(context: Context, appId: Int) = File(context.filesDir, "games/$appId.facts")
        private fun paper(context: Context, appId: Int) = File(context.filesDir, "games/$appId.licence")

        fun load(context: Context, appId: Int): SteamFacts? = try {
            // Earlier versions kept what was seen in the game's files under this name too. Such a file
            // says nothing of Steam, so Steam is asked again.
            file(context, appId).takeIf { it.isFile }?.let { JSONObject(it.readText()) }
                ?.takeIf { it.has("build") && it.has("extras") }?.let(::SteamFacts)
        } catch (e: Exception) {
            null
        }

        fun forget(context: Context, appId: Int) {
            file(context, appId).delete()
            paper(context, appId).delete()
        }

        /** Asks Steam about a game. [content] has it read already; [parts] are those being downloaded, if any are. */
        fun learn(context: Context, link: SteamLink, content: GameContent, appId: Int, parts: Collection<Int>?): SteamFacts {
            val common = content.section(appId, "common")
            val depots = content.section(appId, "depots")
            val cloud = content.section(appId, "ufs")
            val listed = content.section(appId, "extended")?.get("listofdlc")?.value.orEmpty().split(',').mapNotNull { it.trim().toIntOrNull() }
            // Pieces of the game that come with something bought for it.
            val owners = depots?.children.orEmpty().mapNotNull { depot ->
                val id = depot.name?.toIntOrNull() ?: return@mapNotNull null
                (depot["dlcappid"].value?.toIntOrNull() ?: return@mapNotNull null) to id
            }.groupBy({ it.first }, { it.second })
            val ids = (listed + owners.keys).distinct().take(MOST_EXTRAS)
            val extras = JSONArray()
            for ((id, info) in products(link, ids)) {
                val own = info.child("depots")?.children.orEmpty().any { it["manifests"].children.isNotEmpty() }
                extras.put(
                    JSONObject().put("id", id).put("name", info.child("common")?.get("name")?.value.orEmpty())
                        .put("parts", JSONArray(owners[id].orEmpty())).put("apart", id !in owners && own),
                )
            }
            val saved = JSONObject()
                .put("build", depots?.get("branches")?.get("public")?.get("buildid")?.value?.toIntOrNull() ?: 0)
                .put("languages", JSONArray(languages(common)))
                .put("categories", JSONArray(common?.get("category")?.children.orEmpty().filter { it.value == "1" }.mapNotNull { it.name?.substringAfterLast('_')?.toIntOrNull() }))
                .put("room", cloud?.get("quota")?.value?.toLongOrNull() ?: 0)
                .put("saves", cloud?.get("maxnumfiles")?.value?.toIntOrNull() ?: 0)
                .put("rules", JSONArray(rules(cloud).map { it.line() }))
                .put("parts", JSONArray(parts ?: load(context, appId)?.parts.orEmpty()))
                .put("extras", extras)
            file(context, appId).apply { parentFile?.mkdirs() }.writeText(saved.toString())
            return SteamFacts(saved)
        }

        private fun KeyValue.child(name: String) = children.firstOrNull { it.name == name }

        private fun languages(common: KeyValue?): List<String> {
            val supported = common?.get("supported_languages")?.children.orEmpty().filter { it["supported"].value == "true" || it["supported"].value == "1" }
            return supported.ifEmpty { common?.get("languages")?.children.orEmpty().filter { it.value == "1" } }.mapNotNull { it.name }
        }

        /** The files that Steam itself brings to the cloud, for games that do not. */
        private fun rules(cloud: KeyValue?): List<SaveRule> = cloud?.get("savefiles")?.children.orEmpty().mapNotNull { rule ->
            val systems = rule["platforms"].children.mapNotNull { it.value?.lowercase() }
            if (systems.isNotEmpty() && systems.none { it == WINDOWS || it == "all" }) return@mapNotNull null
            val root = rule["root"].value ?: return@mapNotNull null
            SaveRule(root, rule["path"].value.orEmpty(), rule["pattern"].value.orEmpty().ifEmpty { "*" }, rule["recursive"].value == "1")
        }

        private fun products(link: SteamLink, ids: List<Int>): Map<Int, KeyValue> {
            if (ids.isEmpty()) return emptyMap()
            val tokens = link.apps.picsGetAccessTokens(ids, emptyList()).toFuture().answer().appTokens
            return link.apps.picsGetProductInfo(ids.map { PICSRequest(it, tokens[it] ?: 0L) }, emptyList()).toFuture().answer()
                .results.flatMap { it.apps.entries }.associate { it.key to it.value.keyValues }
        }

        private val key by lazy {
            KeyFactory.getInstance("RSA").generatePublic(X509EncodedKeySpec(KeyDictionary.getPublicKey(EUniverse.Public)))
        }

        /** The kept paper that [user] owns the game, if it is Steam's own and still counts. */
        fun licence(context: Context, appId: Int, user: Long): Licence? = try {
            paper(context, appId).takeIf { it.isFile }?.let { Licence.read(it.readBytes()) }
                ?.takeIf { it.user == user && it.app == appId && it.expires > System.currentTimeMillis() / 1000 && it.genuine(key) }
        } catch (e: IOException) {
            null
        }

        /** Asks Steam for that paper. Null means that Steam says no; it saying nothing is an [IOException]. */
        fun askLicence(context: Context, link: SteamLink, appId: Int, user: Long): Licence? {
            val said = link.apps.getAppOwnershipTicket(appId).toFuture().answer()
            if (said.result == EResult.AccessDenied) {
                paper(context, appId).delete()
                return null
            }
            if (said.result != EResult.OK) throw IOException("Steam result ${said.result}")
            paper(context, appId).apply { parentFile?.mkdirs() }.writeBytes(said.ticket)
            return licence(context, appId, user) ?: throw IOException("Steam's paper cannot be read")
        }
    }
}

internal fun JSONObject.strings(name: String): List<String> = (optJSONArray(name) ?: JSONArray()).let { all -> (0 until all.length()).map(all::getString) }
internal fun JSONObject.numbers(name: String): List<Int> = (optJSONArray(name) ?: JSONArray()).let { all -> (0 until all.length()).map(all::getInt) }
