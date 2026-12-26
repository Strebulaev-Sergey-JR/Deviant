package app.gamedeck

import org.json.JSONObject
import java.io.IOException
import java.net.HttpURLConnection
import java.net.URL
import java.net.URLEncoder
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale

/** Steam answered, but refused [request]. [result] is Steam's EResult. */
class SteamException(val result: Int, request: String) : IOException("Steam result $result to $request") {
    init {
        val line = "  ${SimpleDateFormat("HH:mm:ss", Locale.US).format(Date())} $message"
        synchronized(told) {
            if (told.size == TOLD) told.removeFirst()
            told.addLast(line)
        }
    }

    companion object {
        private const val TOLD = 4
        private val told = ArrayDeque<String>()

        /** What Steam turned down while this process ran, newest last, for a report. */
        fun turnedDown(): List<String> = synchronized(told) { told.toList() }
    }
}

/**
 * The part of IAuthenticationService the app needs. Request and response bodies carry credentials,
 * so nothing here may be logged.
 */
object SteamAuthApi {
    private const val BASE = "https://api.steampowered.com/IAuthenticationService/"
    private const val PLATFORM_STEAM_CLIENT = 1
    private const val OS_ANDROID = -500

    fun beginQr(deviceName: String): JSONObject = post(
        "BeginAuthSessionViaQR",
        JSONObject().put("device_details", device(deviceName)).put("website_id", "Client"),
    )

    fun passwordKey(account: String): JSONObject =
        get("GetPasswordRSAPublicKey", JSONObject().put("account_name", account))

    fun beginPassword(deviceName: String, account: String, encryptedPassword: String, timestamp: String): JSONObject =
        post(
            "BeginAuthSessionViaCredentials",
            JSONObject()
                .put("account_name", account)
                .put("encrypted_password", encryptedPassword)
                .put("encryption_timestamp", timestamp)
                .put("persistence", 1)
                .put("website_id", "Client")
                .put("device_details", device(deviceName)),
        )

    fun submitCode(clientId: String, steamId: String, code: String, codeType: Int) {
        post(
            "UpdateAuthSessionWithSteamGuardCode",
            JSONObject().put("client_id", clientId).put("steamid", steamId).put("code", code).put("code_type", codeType),
        )
    }

    fun poll(clientId: String, requestId: String): JSONObject =
        post("PollAuthSessionStatus", JSONObject().put("client_id", clientId).put("request_id", requestId))

    fun renew(refreshToken: String, steamId: String): JSONObject = post(
        "GenerateAccessTokenForApp",
        JSONObject().put("refresh_token", refreshToken).put("steamid", steamId).put("renewal_type", 1),
    )

    private fun device(name: String) = JSONObject()
        .put("device_friendly_name", name)
        .put("platform_type", PLATFORM_STEAM_CLIENT)
        .put("os_type", OS_ANDROID)

    private fun get(method: String, input: JSONObject): JSONObject =
        read(open("$BASE$method/v1/?${form(input)}"))

    private fun post(method: String, input: JSONObject): JSONObject {
        val connection = open("$BASE$method/v1/")
        connection.requestMethod = "POST"
        connection.doOutput = true
        connection.setRequestProperty("Content-Type", "application/x-www-form-urlencoded")
        connection.outputStream.use { it.write(form(input).toByteArray()) }
        return read(connection)
    }

    private fun form(input: JSONObject) = "input_json=" + URLEncoder.encode(input.toString(), "UTF-8")

    private fun open(url: String) = (URL(url).openConnection() as HttpURLConnection).apply {
        connectTimeout = 15_000
        readTimeout = 20_000
        instanceFollowRedirects = false
    }

    private fun read(connection: HttpURLConnection): JSONObject {
        var done = false
        try {
            val status = connection.responseCode
            val result = connection.getHeaderField("x-eresult")?.toIntOrNull()
            if (result != null && result != 1) throw SteamException(result, connection.url.path.removePrefix("/IAuthenticationService/").substringBefore('/'))
            if (status != 200) throw IOException("HTTP $status")
            val body = connection.inputStream.bufferedReader().use { it.readText() }
            done = true
            return JSONObject(body).optJSONObject("response") ?: JSONObject()
        } catch (e: org.json.JSONException) {
            throw IOException("Unreadable answer from Steam")
        } finally {
            if (!done) connection.disconnect()
        }
    }
}
