package app.gamedeck

import android.content.Context
import org.json.JSONArray
import org.json.JSONObject
import java.io.IOException
import java.net.HttpURLConnection
import java.net.URL
import java.security.SecureRandom
import java.util.UUID

/**
 * Turns the saved refresh token into the cookies Steam's websites expect, plus the access token
 * inside them, which the Web API accepts too. They are good for a day and kept that long, so that the
 * library needs neither a new sign-in round nor the phone's whole web engine to look for cookies in.
 * Everything here is a credential: never log it.
 */
class WebSession private constructor(
    private val steamId: String,
    /** Pairs of site address and Set-Cookie value. */
    val cookies: List<Pair<String, String>>,
    val accessToken: String,
    private val expiresAt: Long,
) {
    private fun toKeep() = JSONObject()
        .put("steamid", steamId)
        .put("token", accessToken)
        .put("cookies", JSONArray(cookies.map { (site, cookie) -> JSONArray(listOf(site, cookie)) }))

    companion object {
        private var cached: WebSession? = null

        @Synchronized
        fun get(context: Context, session: Session): WebSession {
            val now = System.currentTimeMillis() / 1000
            fun good(web: WebSession?) = web?.takeIf { it.steamId == session.steamId && it.expiresAt > now + 300 }
            good(cached)?.let { return it }
            val store = SessionStore(context)
            val web = good(store.loadWeb()?.let(::kept)) ?: open(session).also { store.saveWeb(it.toKeep()) }
            cached = web
            return web
        }

        @Synchronized
        fun clear(context: Context) {
            cached = null
            SessionStore(context).clearWeb()
        }

        private fun kept(web: JSONObject): WebSession? {
            val cookies = web.optJSONArray("cookies") ?: return null
            val token = web.optString("token")
            return WebSession(
                web.optString("steamid"),
                (0 until cookies.length()).map { cookies.getJSONArray(it).run { getString(0) to getString(1) } },
                token,
                Session.claims(token).optLong("exp"),
            )
        }

        private fun open(session: Session): WebSession {
            val sessionId = ByteArray(12).also { SecureRandom().nextBytes(it) }.joinToString("") { "%02x".format(it) }
            val (body, _) = post(
                "https://login.steampowered.com/jwt/finalizelogin",
                mapOf(
                    "nonce" to session.refreshToken,
                    "sessionid" to sessionId,
                    "redir" to "https://steamcommunity.com/login/home/?goto=",
                ),
            )
            val reply = JSONObject(body)
            val transfers = reply.optJSONArray("transfer_info")
                ?: throw SteamException(reply.optInt("error", 2), "finalizelogin")

            val cookies = mutableListOf<Pair<String, String>>()
            var token = ""
            for (i in 0 until transfers.length()) {
                val transfer = transfers.getJSONObject(i)
                val url = transfer.getString("url")
                val params = transfer.getJSONObject("params")
                val fields = params.keys().asSequence().associateWith { params.getString(it) } +
                    ("steamID" to session.steamId)
                val site = "https://" + URL(url).host
                // One site failing must not lose the others.
                val set = try {
                    post(url, fields).second
                } catch (e: IOException) {
                    continue
                }
                for (cookie in set) {
                    cookies += site to cookie
                    if (cookie.startsWith("steamLoginSecure=")) {
                        val value = cookie.substringAfter('=').substringBefore(';')
                        val found = value.substringAfter("%7C%7C", "")
                        if (found.isNotEmpty() && (token.isEmpty() || site.endsWith("store.steampowered.com"))) token = found
                    }
                }
                cookies += site to "sessionid=$sessionId; Path=/; Secure; SameSite=None"
            }
            if (token.isEmpty()) throw IOException("Steam sent no web session")
            return WebSession(session.steamId, cookies, token, Session.claims(token).optLong("exp"))
        }

        private fun post(url: String, fields: Map<String, String>): Pair<String, List<String>> {
            require(url.startsWith("https://"))
            val boundary = "gamedeck-" + UUID.randomUUID()
            val body = buildString {
                for ((name, value) in fields) {
                    append("--$boundary\r\nContent-Disposition: form-data; name=\"$name\"\r\n\r\n$value\r\n")
                }
                append("--$boundary--\r\n")
            }
            val connection = URL(url).openConnection() as HttpURLConnection
            try {
                connection.connectTimeout = 15_000
                connection.readTimeout = 20_000
                connection.instanceFollowRedirects = false
                connection.requestMethod = "POST"
                connection.doOutput = true
                connection.setRequestProperty("Content-Type", "multipart/form-data; boundary=$boundary")
                connection.setRequestProperty("Origin", "https://steamcommunity.com")
                connection.outputStream.use { it.write(body.toByteArray()) }
                if (connection.responseCode != 200) throw IOException("HTTP ${connection.responseCode}")
                val cookies = connection.headerFields.entries
                    .filter { it.key.equals("Set-Cookie", ignoreCase = true) }
                    .flatMap { it.value }
                return connection.inputStream.bufferedReader().use { it.readText() } to cookies
            } finally {
                connection.disconnect()
            }
        }
    }
}
