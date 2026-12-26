package app.gamedeck.play

import android.app.Activity
import android.app.AlertDialog
import android.content.Intent
import android.os.Handler
import android.os.Looper
import android.view.View
import android.view.WindowManager
import android.widget.Button
import android.widget.EditText
import android.widget.TextView
import android.widget.Toast
import app.gamedeck.Language
import app.gamedeck.R
import app.gamedeck.notice
import app.gamedeck.showFullscreen
import app.gamedeck.themed
import org.json.JSONObject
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
     * What has been typed, by what it is about. Kept until it is sent: a window closed by mistake must
     * not cost it, and what was written about one game has no place in another's report.
     */
    private val drafts = HashMap<String, String>()

    fun show(activity: Activity, title: String, note: String) {
        val address = activity.getString(R.string.report_address)
        val view = activity.layoutInflater.inflate(R.layout.report_dialog, null)
        val message = view.findViewById<EditText>(R.id.report_message)
        val status = view.findViewById<TextView>(R.id.report_status)
        val show = view.findViewById<Button>(R.id.report_show)
        val whole = view.findViewById<TextView>(R.id.report_text)
        view.findViewById<TextView>(R.id.report_intro).setText(if (address.isEmpty()) R.string.report_share_intro else R.string.report_intro)
        message.setText(drafts[title])
        val builder = AlertDialog.Builder(activity)
            .setTitle(R.string.send_report)
            .setView(view)
            .setPositiveButton(if (address.isEmpty()) R.string.report_share else R.string.report_send, null)
            .setNegativeButton(android.R.string.cancel, null)
        if (address.isNotEmpty()) builder.setNeutralButton(R.string.report_share, null)
        val dialog = builder.showFullscreen()
        dialog.window?.setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_ADJUST_RESIZE)
        dialog.setCanceledOnTouchOutside(false)
        dialog.setOnDismissListener { drafts[title] = message.text.toString() }
        // Set after showing, so that a press does not close the window by itself.
        val send = dialog.getButton(AlertDialog.BUTTON_POSITIVE)
        val other = dialog.getButton(AlertDialog.BUTTON_NEUTRAL)
        send.isEnabled = false
        other?.isEnabled = false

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
                send.isEnabled = true
                other?.isEnabled = true
                val elsewhere = { share(activity, title, message.text.toString(), report) }
                other?.setOnClickListener { elsewhere() }
                send.setOnClickListener {
                    if (address.isEmpty()) return@setOnClickListener elsewhere()
                    send.isEnabled = false
                    fun say(said: Int, colour: Int) {
                        status.setText(said)
                        status.setTextColor(colour)
                        status.visibility = View.VISIBLE
                    }
                    say(R.string.report_sending, activity.themed(R.attr.textMuted))
                    val words = message.text.toString()
                    thread {
                        val number = post(address, title, words, report)
                        // Not the screen's own queue: the outcome is told also when the screen is gone.
                        Handler(Looper.getMainLooper()).post {
                            val open = dialog.isShowing && !activity.isDestroyed
                            if (number != null) {
                                if (open) {
                                    message.setText("")
                                    dialog.dismiss()
                                }
                                drafts.remove(title)
                                Toast.makeText(app, spoken.getString(R.string.report_sent, number), Toast.LENGTH_LONG).show()
                            } else if (open) {
                                send.isEnabled = true
                                say(R.string.report_failed, activity.getColor(R.color.caution))
                            } else if (!activity.isDestroyed) {
                                activity.notice(activity.getString(R.string.report_failed))
                            } else {
                                Toast.makeText(app, spoken.getString(R.string.report_failed), Toast.LENGTH_LONG).show()
                            }
                        }
                    }
                }
            }
        }
    }

    /** The number the report was filed under, or null when it did not get through. */
    private fun post(address: String, title: String, message: String, report: String): Int? = try {
        val connection = URL(address).openConnection() as HttpURLConnection
        try {
            connection.connectTimeout = 15_000
            connection.readTimeout = 30_000
            connection.requestMethod = "POST"
            connection.doOutput = true
            connection.setRequestProperty("Content-Type", "application/json")
            val body = JSONObject().put("title", title).put("message", message).put("report", report)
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
