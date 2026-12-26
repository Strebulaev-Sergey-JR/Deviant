package app.gamedeck.play

import android.app.Activity
import android.content.ActivityNotFoundException
import android.content.Context
import android.content.Intent
import android.net.Uri
import android.provider.OpenableColumns
import app.gamedeck.R
import app.gamedeck.size
import app.gamedeck.toast
import org.json.JSONException
import org.json.JSONObject
import java.io.File
import java.io.IOException
import java.io.InputStream
import java.io.OutputStream
import java.net.HttpURLConnection
import java.net.URL
import java.util.UUID
import kotlin.concurrent.thread

/** A report that has not been sent yet. Read and changed on the main thread only. */
class ReportDraft {
    var text = ""
    val files = ArrayList<ReportFile>()
    /** How many chosen files are still being copied. */
    var adding = 0
    var sending = false
    var sent = false
    var percent: Int? = null
    var said: String? = null
    var wrong = false
    /** Redraws the window that shows this draft, while there is one. */
    var changed: (() -> Unit)? = null

    fun say(words: String, wrong: Boolean = false) {
        said = words
        this.wrong = wrong
        changed?.invoke()
    }
}

/** A picture or video that goes with a report: our own copy, as the leave to read the chosen one does not last. */
class ReportFile(val file: File, val name: String, val type: String, val size: Long) {
    /** What the relay knows it by, once it has it: another try does not send it again. */
    @Volatile var stored: String? = null
}

/** Choosing the pictures and videos of a report, and getting them to the relay, see server/report. */
object ReportFiles {
    // The relay holds to the same limits and kinds.
    const val COUNT = 4
    const val BYTES = 50L * 1024 * 1024
    private val KINDS = setOf(
        "image/jpeg", "image/png", "image/webp", "image/gif", "image/heic", "image/heif",
        "video/mp4", "video/webm", "video/3gpp", "video/quicktime", "video/x-matroska",
    )
    private const val PICK = 44
    private const val OLD = 24 * 60 * 60 * 1000L

    private var picking: ReportDraft? = null

    fun pick(activity: Activity, draft: ReportDraft) {
        picking = draft
        val choose = Intent(Intent.ACTION_GET_CONTENT).addCategory(Intent.CATEGORY_OPENABLE).setType("*/*")
            .putExtra(Intent.EXTRA_MIME_TYPES, arrayOf("image/*", "video/*"))
            .putExtra(Intent.EXTRA_ALLOW_MULTIPLE, true)
        try {
            activity.startActivityForResult(choose, PICK)
        } catch (e: ActivityNotFoundException) {
            picking = null
            activity.toast(R.string.web_no_app)
        }
    }

    fun picked(activity: Activity, code: Int, result: Int, data: Intent?) {
        if (code != PICK) return
        val draft = picking ?: return
        picking = null
        if (result != Activity.RESULT_OK || data == null) return
        val several = data.clipData
        val chosen = if (several == null) listOfNotNull(data.data) else List(several.itemCount) { several.getItemAt(it).uri }
        val room = (COUNT - draft.files.size - draft.adding).coerceAtLeast(0)
        draft.said = null
        if (chosen.size > room) draft.say(activity.getString(R.string.report_attach_many, COUNT), wrong = true)
        val taken = chosen.take(room)
        draft.adding += taken.size
        draft.changed?.invoke()
        thread {
            val folder = File(activity.cacheDir, "report-files").apply { mkdirs() }
            // Copies of drafts that went with their process.
            folder.listFiles().orEmpty().filter { System.currentTimeMillis() - it.lastModified() > OLD }.forEach { it.delete() }
            for (uri in taken) {
                val name = name(activity, uri)
                val type = activity.contentResolver.getType(uri).orEmpty()
                val file = File(folder, UUID.randomUUID().toString())
                val refused = if (type in KINDS) copy(activity, uri, file) else R.string.report_attach_type
                val kept = if (refused == null) ReportFile(file, name, type, file.length()) else null
                if (kept == null) file.delete()
                activity.runOnUiThread {
                    draft.adding--
                    if (kept != null) draft.files.add(kept)
                    when (refused) {
                        null -> draft.changed?.invoke()
                        R.string.report_attach_large -> draft.say(activity.getString(refused, name, activity.size(BYTES)), wrong = true)
                        else -> draft.say(activity.getString(refused, name), wrong = true)
                    }
                }
            }
        }
    }

    private fun name(context: Context, uri: Uri): String {
        val told = context.contentResolver.query(uri, arrayOf(OpenableColumns.DISPLAY_NAME), null, null, null)?.use {
            if (it.moveToFirst()) it.getString(0) else null
        }
        return told ?: uri.lastPathSegment.orEmpty()
    }

    /** Null when [to] has all of it, else the words that say why not. */
    private fun copy(context: Context, from: Uri, to: File): Int? = try {
        val input = context.contentResolver.openInputStream(from)
        when {
            input == null -> R.string.report_attach_unread
            !input.use { source -> to.outputStream().use { pour(source, it, BYTES) } } -> R.string.report_attach_large
            to.length() == 0L -> R.string.report_attach_unread
            else -> null
        }
    } catch (e: IOException) {
        R.string.report_attach_unread
    } catch (e: SecurityException) {
        R.string.report_attach_unread
    }

    /** False, and it stops, as soon as there is more than [limit]. [told] hears how much has gone. */
    private fun pour(from: InputStream, to: OutputStream, limit: Long, told: (Long) -> Unit = {}): Boolean {
        val buffer = ByteArray(64 * 1024)
        var gone = 0L
        while (true) {
            val count = from.read(buffer)
            if (count < 0) return true
            gone += count
            if (gone > limit) return false
            to.write(buffer, 0, count)
            told(gone)
        }
    }

    /**
     * Sends those of [files] that the relay does not have yet and gives the names of all of them, or
     * null as soon as one does not get through. [told] hears which one is going and how far it is.
     */
    fun upload(address: String, files: List<ReportFile>, told: (Int, Int) -> Unit): List<String>? {
        return files.mapIndexed { index, file ->
            file.stored ?: send(address, file) { told(index + 1, it) }?.also { file.stored = it } ?: return null
        }
    }

    private fun send(address: String, file: ReportFile, told: (Int) -> Unit): String? = try {
        val connection = URL("${address.trimEnd('/')}/file").openConnection() as HttpURLConnection
        try {
            connection.connectTimeout = 15_000
            // The relay answers only once the file is stored.
            connection.readTimeout = 120_000
            connection.requestMethod = "POST"
            connection.doOutput = true
            connection.setRequestProperty("Content-Type", file.type)
            connection.setFixedLengthStreamingMode(file.size)
            var last = -1
            file.file.inputStream().use { from ->
                connection.outputStream.use { to ->
                    pour(from, to, file.size) { gone ->
                        val percent = (gone * 100 / file.size).toInt()
                        if (percent != last) {
                            last = percent
                            told(percent)
                        }
                    }
                }
            }
            if (connection.responseCode != 201) {
                null
            } else {
                JSONObject(connection.inputStream.bufferedReader().use { it.readText() }).getString("file")
            }
        } finally {
            connection.disconnect()
        }
    } catch (e: IOException) {
        null
    } catch (e: JSONException) {
        null
    }
}
