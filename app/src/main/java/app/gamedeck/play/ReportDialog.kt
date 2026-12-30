package app.gamedeck.play

import android.app.Activity
import android.app.AlertDialog
import android.content.Context
import android.content.Intent
import android.os.Handler
import android.os.Looper
import android.view.View
import android.view.WindowManager
import android.widget.Button
import android.widget.EditText
import android.widget.ImageButton
import android.widget.LinearLayout
import android.widget.ProgressBar
import android.widget.Switch
import android.widget.TextView
import android.widget.Toast
import app.gamedeck.Language
import app.gamedeck.R
import app.gamedeck.notice
import app.gamedeck.showFullscreen
import app.gamedeck.size
import app.gamedeck.themed
import org.json.JSONArray
import org.json.JSONObject
import java.io.File
import java.io.IOException
import java.net.HttpURLConnection
import java.net.URL
import kotlin.concurrent.thread

/**
 * A report with the player's own words on top. It goes to our own address, which files it, so no
 * account of any kind is needed; or through whatever the player picks, when that cannot be done.
 */
object ReportDialog {
    /**
     * What has been typed and attached, by what it is about. Kept until it is sent: a window closed by
     * mistake must not cost it, and what was written about one game has no place in another's report.
     */
    private val drafts = HashMap<String, ReportDraft>()

    fun show(activity: Activity, title: String, note: String) {
        val address = activity.getString(R.string.report_address)
        val view = activity.layoutInflater.inflate(R.layout.report_dialog, null)
        val message = view.findViewById<EditText>(R.id.report_message)
        val status = view.findViewById<TextView>(R.id.report_status)
        val show = view.findViewById<Button>(R.id.report_show)
        val whole = view.findViewById<TextView>(R.id.report_text)
        val rows = view.findViewById<LinearLayout>(R.id.report_files)
        val attach = view.findViewById<Button>(R.id.report_attach)
        val limits = view.findViewById<TextView>(R.id.report_limits)
        val progress = view.findViewById<ProgressBar>(R.id.report_progress)
        view.findViewById<TextView>(R.id.report_intro).setText(if (address.isEmpty()) R.string.report_share_intro else R.string.report_intro)
        val draft = drafts.getOrPut(title) { ReportDraft() }
        // The system may have cleared its cache meanwhile.
        draft.files.removeAll { it.stored == null && !it.file.exists() }
        message.setText(draft.text)
        view.findViewById<Switch>(R.id.report_detailed).run {
            isChecked = Pace.detailed(activity)
            setOnCheckedChangeListener { _, on -> Pace.detail(activity, on) }
        }
        // Files go only to our own address.
        if (address.isEmpty()) {
            attach.visibility = View.GONE
            limits.visibility = View.GONE
        }
        limits.text = activity.getString(R.string.report_attach_note, ReportFiles.COUNT, activity.size(ReportFiles.BYTES))
        attach.setOnClickListener { ReportFiles.pick(activity, draft) }
        val builder = AlertDialog.Builder(activity)
            .setTitle(R.string.send_report)
            .setView(view)
            .setPositiveButton(if (address.isEmpty()) R.string.report_share else R.string.report_send, null)
            .setNegativeButton(android.R.string.cancel, null)
        if (address.isNotEmpty()) builder.setNeutralButton(R.string.report_share, null)
        val dialog = builder.showFullscreen()
        dialog.window?.setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_ADJUST_RESIZE)
        dialog.setCanceledOnTouchOutside(false)
        dialog.setOnDismissListener {
            draft.text = message.text.toString()
            draft.changed = null
        }
        // Set after showing, so that a press does not close the window by itself.
        val send = dialog.getButton(AlertDialog.BUTTON_POSITIVE)
        val other = dialog.getButton(AlertDialog.BUTTON_NEUTRAL)
        send.isEnabled = false
        other?.isEnabled = false
        var read = false

        fun tell() {
            if (draft.sent) return dialog.dismiss()
            rows.removeAllViews()
            for (file in draft.files) {
                val row = activity.layoutInflater.inflate(R.layout.report_attachment, rows, false)
                row.findViewById<TextView>(R.id.attachment_name).text = "${file.name} · ${activity.size(file.size)}"
                row.findViewById<ImageButton>(R.id.attachment_remove).run {
                    contentDescription = activity.getString(R.string.report_attach_remove, file.name)
                    isEnabled = !draft.sending
                    setOnClickListener {
                        draft.files.remove(file)
                        file.file.delete()
                        draft.said = null
                        draft.changed?.invoke()
                    }
                }
                rows.addView(row)
            }
            message.isEnabled = !draft.sending
            attach.isEnabled = !draft.sending && draft.files.size + draft.adding < ReportFiles.COUNT
            send.isEnabled = read && !draft.sending && draft.adding == 0
            progress.visibility = if (draft.percent == null) View.GONE else View.VISIBLE
            progress.progress = draft.percent ?: 0
            val said = if (draft.adding > 0) activity.getString(R.string.report_attach_adding) else draft.said
            status.text = said
            status.setTextColor(if (draft.wrong && draft.adding == 0) activity.getColor(R.color.caution) else activity.themed(R.attr.textMuted))
            status.visibility = if (said == null) View.GONE else View.VISIBLE
        }
        draft.changed = ::tell
        tell()

        // Reading the logs takes a moment.
        val app = activity.applicationContext
        val spoken = Language.wrap(app)
        thread {
            val report = Report.text(app, title, note)
            activity.runOnUiThread {
                if (!dialog.isShowing) return@runOnUiThread
                whole.text = report
                show.isEnabled = true
                show.setOnClickListener {
                    whole.visibility = if (whole.visibility == View.VISIBLE) View.GONE else View.VISIBLE
                }
                read = true
                send.isEnabled = !draft.sending && draft.adding == 0
                other?.isEnabled = true
                val elsewhere = { share(activity, title, message.text.toString(), report) }
                other?.setOnClickListener { elsewhere() }
                send.setOnClickListener {
                    if (address.isEmpty()) return@setOnClickListener elsewhere()
                    draft.text = message.text.toString()
                    draft.sending = true
                    draft.say(activity.getString(R.string.report_sending))
                    val words = draft.text
                    val files = draft.files.toList()
                    // Not the screen's own queue: the outcome is told also when the screen is gone.
                    val main = Handler(Looper.getMainLooper())
                    thread {
                        val stored = ReportFiles.upload(address, files) { at, percent ->
                            main.post {
                                draft.percent = percent
                                draft.say(spoken.getString(R.string.report_uploading, at, files.size, percent))
                            }
                        }
                        // What was measured goes along as well; a report without it still goes.
                        val measured = stored?.let { measured(app, address) }
                        val number = stored?.let { it + listOfNotNull(measured) }?.let {
                            main.post {
                                draft.percent = null
                                draft.say(spoken.getString(R.string.report_sending))
                            }
                            post(address, title, words, report, it)
                        }
                        main.post {
                            draft.sending = false
                            draft.percent = null
                            val open = draft.changed != null && !activity.isDestroyed
                            if (number != null) {
                                draft.sent = true
                                drafts.remove(title)
                                draft.files.forEach { it.file.delete() }
                                if (open) draft.changed?.invoke()
                                Toast.makeText(app, spoken.getString(R.string.report_sent, number), Toast.LENGTH_LONG).show()
                            } else {
                                val failed = spoken.getString(if (stored == null) R.string.report_files_failed else R.string.report_failed)
                                draft.say(failed, wrong = true)
                                if (!open) {
                                    if (!activity.isDestroyed) {
                                        activity.notice(failed)
                                    } else {
                                        Toast.makeText(app, failed, Toast.LENGTH_LONG).show()
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    /** The name the relay gave to the file of measurements, or null where there is none or it was not taken. */
    private fun measured(context: Context, address: String): String? {
        val packed = File(context.cacheDir, "report-files/measurements.gz")
        if (!Measured.pack(context, packed) { Report.clean(context, it) }) return null
        val file = ReportFile(packed, packed.name, "application/gzip", packed.length())
        return ReportFiles.upload(address, listOf(file)) { _, _ -> }?.single().also { packed.delete() }
    }

    /** The answer of the activity to the choice of pictures and videos. */
    fun picked(activity: Activity, code: Int, result: Int, data: Intent?) = ReportFiles.picked(activity, code, result, data)

    /** The number the report was filed under, or null when it did not get through. */
    private fun post(address: String, title: String, message: String, report: String, files: List<String>): Int? = try {
        val connection = URL(address).openConnection() as HttpURLConnection
        try {
            connection.connectTimeout = 15_000
            connection.readTimeout = 30_000
            connection.requestMethod = "POST"
            connection.doOutput = true
            connection.setRequestProperty("Content-Type", "application/json")
            val body = JSONObject().put("title", title).put("message", message).put("report", report)
                .put("files", JSONArray(files))
            connection.outputStream.use { it.write(body.toString().toByteArray()) }
            if (connection.responseCode != 201) {
                null
            } else {
                JSONObject(connection.inputStream.bufferedReader().use { it.readText() }).getInt("number")
            }
        } finally {
            connection.disconnect()
        }
    } catch (e: IOException) {
        null
    } catch (e: org.json.JSONException) {
        null
    }

    private fun share(activity: Activity, title: String, message: String, report: String) {
        val send = Intent(Intent.ACTION_SEND).setType("text/plain")
            .putExtra(Intent.EXTRA_SUBJECT, title)
            .putExtra(Intent.EXTRA_TEXT, if (message.isBlank()) report else "$message\n\n$report")
        activity.startActivity(Intent.createChooser(send, activity.getString(R.string.send_report)))
    }
}
