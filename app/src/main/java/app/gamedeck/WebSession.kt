package app.gamedeck

import android.webkit.CookieManager
import org.json.JSONObject
import java.io.IOException
import java.net.HttpURLConnection
import java.net.URL
import java.security.SecureRandom
import java.util.UUID

/**
 * Turns the saved refresh token into the cookies Steam's websites expect, plus the access token
 * inside them, which the Web API accepts too. Everything here is a credential: never log it.
 */
class WebSession private constructor(
    /** Pairs of site address and Set-Cookie value. */
    val cookies: List<Pair<String, String>>,
    val accessToken: String,
    private val expiresAt: Long,
) {
    companion object {
        private var cached: Pair<String, WebSession>? = null

        @Synchronized
        fun get(session: Session): WebSession {
            val now = System.currentTimeMillis() / 1000
            cached?.let { (token, web) -> if (token == session.refreshToken && web.expiresAt > now + 300) return web }
            val web = fromCookies(session)?.takeIf { it.expiresAt > now + 300 } ?: open(session)
            cached = session.refreshToken to web
            return web
        }

        @Synchronized
        fun clear() {
            cached = null
        }

        /** The store and community cookies of an earlier launch, so pages open without a new sign-in round. */
        private fun fromCookies(session: Session): WebSession? {
            val manager = CookieManager.getInstance()
            var accessToken = ""
            for (site in listOf("https://steamcommunity.com", "https://store.steampowered.com")) {
                val value = manager.getCookie(site)?.split("; ")
                    ?.firstOrNull { it.startsWith("steamLoginSecure=${session.steamId}%7C%7C") }
                    ?: return null
                accessToken = value.substringAfter("%7C%7C")
            }
            return WebSession(emptyList(), accessToken, Session.claims(accessToken).optLong("exp"))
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
                ?: throw SteamException(reply.optInt("error", 2))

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
            return WebSession(cookies, token, Session.claims(token).optLong("exp"))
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
