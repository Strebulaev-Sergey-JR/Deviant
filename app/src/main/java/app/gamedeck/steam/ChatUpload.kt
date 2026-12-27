package app.gamedeck.steam

import android.content.Context
import android.graphics.Bitmap
import android.graphics.ImageDecoder
import android.net.Uri
import app.gamedeck.WebSession
import org.json.JSONObject
import java.io.ByteArrayOutputStream
import java.io.IOException
import java.net.HttpURLConnection
import java.net.URL
import java.security.MessageDigest
import java.util.UUID

/**
 * Sends a photo into a conversation the way Steam's web chat does: Steam is told of the file, names
 * a place to put it, and is told once it is there. Not for the main thread.
 */
object ChatUpload {
    private const val CHAT = "https://steamcommunity.com/chat"
    private const val LARGEST = 2048
    private const val PIECE = 32 * 1024

    /** The picture as it is sent: read once, so that every try has it. */
    class Photo(val data: ByteArray, val width: Int, val height: Int) {
        val sha = MessageDigest.getInstance("SHA-1").digest(data).joinToString("") { "%02x".format(it) }
    }

    /** Steam answered, and the answer was no. */
    class Refused(message: String) : IOException(message)

    fun read(context: Context, picture: Uri): Photo {
        val source = ImageDecoder.createSource(context.contentResolver, picture)
        val bitmap = ImageDecoder.decodeBitmap(source) { decoder, info, _ ->
            val wide = info.size.width
            val high = info.size.height
            val longest = maxOf(wide, high)
            if (longest > LARGEST) decoder.setTargetSize(wide * LARGEST / longest, high * LARGEST / longest)
            decoder.allocator = ImageDecoder.ALLOCATOR_SOFTWARE
        }
        val data = ByteArrayOutputStream().also { bitmap.compress(Bitmap.CompressFormat.JPEG, 90, it) }.toByteArray()
        return Photo(data, bitmap.width, bitmap.height)
    }

    /** [committing] hears the file's number before Steam is told to write the message. */
    fun send(web: WebSession, photo: Photo, peer: Peer, committing: (ugc: String) -> Unit, progress: (percent: Int) -> Unit) {
        val data = photo.data

        val cookies = web.cookies.filter { it.first == "https://steamcommunity.com" }
            .associate { it.second.substringBefore(';').let { pair -> pair.substringBefore('=') to pair.substringAfter('=') } }
        val session = cookies["sessionid"] ?: throw Refused("No session with the community")
        val header = cookies.entries.joinToString("; ") { "${it.key}=${it.value}" }
        val file = mapOf(
            "sessionid" to session,
            "l" to "english",
            "file_name" to "photo.jpg",
            "file_sha" to photo.sha,
            "file_type" to "image/jpeg",
            "file_image_width" to photo.width.toString(),
            "file_image_height" to photo.height.toString(),
        )

        val begun = post("$CHAT/beginfileupload/?l=english", file + ("file_size" to data.size.toString()), header)
        val place = begun.getJSONObject("result")
        if (!place.getBoolean("use_https")) throw IOException("Steam offered no safe place for the file")
        val put = URL("https://" + place.getString("url_host") + place.getString("url_path")).openConnection() as HttpURLConnection
        put.connectTimeout = 15_000
        put.readTimeout = 60_000
        put.requestMethod = "PUT"
        put.doOutput = true
        val headers = place.getJSONArray("request_headers")
        for (i in 0 until headers.length()) {
            val one = headers.getJSONObject(i)
            put.setRequestProperty(one.getString("name"), one.getString("value"))
        }
        // Sent piece by piece and unbuffered, so that how far it is can be told.
        put.setFixedLengthStreamingMode(data.size)
        put.outputStream.use { out ->
            var from = 0
            while (from < data.size) {
                val length = minOf(PIECE, data.size - from)
                out.write(data, from, length)
                from += length
                progress((from * 100L / data.size).toInt())
            }
        }
        if (put.responseCode !in 200..299) throw Refused("HTTP ${put.responseCode}")

        val to = if (peer.group) {
            mapOf("chat_group_id" to peer.id.toString(), "chat_id" to peer.room.toString())
        } else {
            mapOf("friend_steamid" to peer.id.toString())
        }
        committing(place.getString("ugcid"))
        post(
            "$CHAT/commitfileupload/",
            file + to + mapOf(
                "success" to "1",
                "spoiler" to "0",
                "ugcid" to place.getString("ugcid"),
                "timestamp" to begun.get("timestamp").toString(),
                "hmac" to begun.getString("hmac"),
            ),
            header,
        )
    }

    private fun post(address: String, fields: Map<String, String>, cookies: String): JSONObject {
        val boundary = "gamedeck-" + UUID.randomUUID()
        val body = buildString {
            for ((name, value) in fields) {
                append("--$boundary\r\nContent-Disposition: form-data; name=\"$name\"\r\n\r\n$value\r\n")
            }
            append("--$boundary--\r\n")
        }
        val connection = URL(address).openConnection() as HttpURLConnection
        try {
            connection.connectTimeout = 15_000
            connection.readTimeout = 30_000
            connection.instanceFollowRedirects = false
            connection.requestMethod = "POST"
            connection.doOutput = true
            connection.setRequestProperty("Content-Type", "multipart/form-data; boundary=$boundary")
            connection.setRequestProperty("Cookie", cookies)
            connection.setRequestProperty("Origin", "https://steamcommunity.com")
            connection.setRequestProperty("Referer", "$CHAT/")
            connection.outputStream.use { it.write(body.toByteArray()) }
            if (connection.responseCode != 200) throw Refused("HTTP ${connection.responseCode}")
            val reply = JSONObject(connection.inputStream.bufferedReader().use { it.readText() })
            if (reply.optInt("success") != 1) throw Refused("Steam refused the file")
            return reply
        } finally {
            connection.disconnect()
        }
    }
}
