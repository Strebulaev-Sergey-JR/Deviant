package app.gamedeck.stores

import org.json.JSONObject
import java.io.ByteArrayInputStream
import java.io.ByteArrayOutputStream
import java.io.IOException
import java.net.HttpURLConnection
import java.net.URL
import java.net.URLEncoder
import java.util.zip.InflaterInputStream

/** Requests to the stores' servers. Errors say the number of the answer only, see [StoreRefused]. */
object StoreHttp {
    class Answer(val code: Int, val body: ByteArray) {
        val text get() = String(body)
    }

    fun encode(words: String): String = URLEncoder.encode(words, "UTF-8")

    fun query(fields: Map<String, String>) = fields.entries.joinToString("&") { "${encode(it.key)}=${encode(it.value)}" }

    /** Any answer at all. With [post] it is sent as a form. */
    fun ask(
        address: String,
        headers: Map<String, String> = emptyMap(),
        post: Map<String, String>? = null,
        json: String? = null,
        method: String = "POST",
    ): Answer {
        if (!address.startsWith("https://")) throw IOException("Not an encrypted address")
        val connection = URL(address).openConnection() as HttpURLConnection
        var done = false
        try {
            connection.connectTimeout = 15_000
            connection.readTimeout = 30_000
            headers.forEach { connection.setRequestProperty(it.key, it.value) }
            val sent = post?.let(::query) ?: json
            if (sent != null) {
                connection.requestMethod = method
                connection.doOutput = true
                connection.setRequestProperty("Content-Type", if (json != null) "application/json" else "application/x-www-form-urlencoded")
                connection.outputStream.use { it.write(sent.toByteArray()) }
            }
            val code = connection.responseCode
            val stream = if (code < 400) connection.inputStream else connection.errorStream
            val body = stream?.use { it.readBytes() } ?: ByteArray(0)
            done = true
            return Answer(code, body)
        } finally {
            if (!done) connection.disconnect()
        }
    }

    /** The body of a good answer. */
    fun get(address: String, headers: Map<String, String> = emptyMap(), post: Map<String, String>? = null, json: String? = null): ByteArray {
        val answer = ask(address, headers, post, json)
        return when (answer.code) {
            in 200..299 -> answer.body
            401, 403 -> throw StoreRefused()
            429, in 500..599 -> throw StoreBusy(answer.code)
            else -> throw IOException("HTTP ${answer.code}")
        }
    }

    fun json(address: String, headers: Map<String, String> = emptyMap(), post: Map<String, String>? = null, body: String? = null) =
        JSONObject(String(get(address, headers, post, body)))

    /** [data] unpacked if it is a zlib stream, as it is if not. */
    fun inflate(data: ByteArray, size: Int = 0): ByteArray {
        // The first byte of zlib names its method, and both together divide by 31.
        if (data.size < 2 || data[0].toInt() and 0x0f != 8 || ((data[0].toInt() and 0xff) * 256 + (data[1].toInt() and 0xff)) % 31 != 0) return data
        val out = ByteArrayOutputStream(maxOf(size, data.size * 3, 32))
        InflaterInputStream(ByteArrayInputStream(data)).use { it.copyTo(out, 1 shl 16) }
        return out.toByteArray()
    }
}
