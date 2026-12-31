package app.gamedeck.steam

import android.app.Activity
import android.app.AlertDialog
import android.graphics.Typeface
import android.net.Uri
import android.os.Build
import android.os.Handler
import android.os.Looper
import android.view.View
import android.view.ViewGroup
import android.view.WindowManager
import android.webkit.WebView
import android.widget.ArrayAdapter
import android.widget.FrameLayout
import android.widget.LinearLayout
import android.widget.ListView
import android.widget.TextView
import android.widget.Toast
import app.gamedeck.Language
import app.gamedeck.R
import app.gamedeck.Session
import app.gamedeck.SteamWeb
import app.gamedeck.WebSession
import app.gamedeck.notice
import app.gamedeck.play.ReportDialog
import app.gamedeck.play.ReportFile
import app.gamedeck.play.ReportFiles
import app.gamedeck.px
import app.gamedeck.showFullscreen
import app.gamedeck.size
import app.gamedeck.themed
import org.json.JSONArray
import org.json.JSONException
import org.json.JSONTokener
import java.io.File
import java.io.IOException
import java.net.HttpURLConnection
import java.net.URL
import java.util.concurrent.Executor
import java.util.zip.GZIPOutputStream
import kotlin.concurrent.thread

/**
 * Collects the layout of Steam's pages, which only a signed-in player sees, so that their look in the
 * app can be put right: every page of the menu one after another, the chat and a friend's menu in it.
 * Nothing on a page is pressed: a friend's menu is opened by the event of a long touch, which only
 * opens it. What is kept is what dump.js lists; it is all shown before the player sends it.
 */
class Survey(private val activity: Activity, private val session: Session, private val worker: Executor) {
    private val main = Handler(Looper.getMainLooper())
    // The chat last: it takes the longest, and there is no going on from it.
    private val pages = entries(session.steamId).sortedBy { it.key == CHAT }
    private val lines = ArrayList<String>()
    private val frame = FrameLayout(activity)
    private val status = TextView(activity, null, 0, R.style.Note).apply {
        setPadding(px(24), px(12), px(24), px(12))
        accessibilityLiveRegion = View.ACCESSIBILITY_LIVE_REGION_POLITE
    }
    private var dialog: AlertDialog? = null
    private var web: WebView? = null
    private var at = 0
    private var collected = 0

    /** What Steam's style sheets have been read for, by their address. */
    private val sheets = HashMap<String, List<String>>()
    private var own = emptyList<String>()

    /** Set while a page is being waited for. */
    private var waiting: Runnable? = null
    private var closed = false

    fun show() {
        // Another chat page would take the talk's place.
        if (Voice.line != null) return activity.notice(activity.getString(R.string.survey_talking))
        AlertDialog.Builder(activity)
            .setTitle(R.string.survey_title)
            .setMessage(R.string.survey_intro)
            .setPositiveButton(R.string.survey_start) { _, _ -> start() }
            .setNegativeButton(android.R.string.cancel, null)
            .show()
    }

    private fun start() {
        own = names(SteamWeb.asset(activity, "skin.css")) + names(SteamWeb.asset(activity, "skin.js"))
        val view = LinearLayout(activity).apply {
            orientation = LinearLayout.VERTICAL
            addView(status, -1, -2)
            addView(frame, LinearLayout.LayoutParams(-1, 0, 1f))
        }
        val shown = AlertDialog.Builder(activity)
            .setTitle(R.string.survey_title)
            .setView(view)
            .setNegativeButton(android.R.string.cancel, null)
            .showFullscreen()
        dialog = shown
        shown.setCanceledOnTouchOutside(false)
        shown.setOnDismissListener {
            closed = true
            main.removeCallbacksAndMessages(null)
            drop()
        }
        shown.window?.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        status.text = activity.getString(R.string.survey_progress, 1, pages.size)
        worker.execute {
            val cookies = runCatching { WebSession.get(activity.applicationContext, session) }
            main.post {
                if (closed) return@post
                cookies.onSuccess {
                    SteamWeb.applyCookies(it)
                    SteamWeb.applyLanguage(activity)
                    next()
                }.onFailure { fail(activity.getString(steamError(it))) }
            }
        }
    }

    private fun fail(words: String) {
        dialog?.dismiss()
        activity.notice(words)
    }

    private fun drop() {
        val gone = web ?: return
        web = null
        frame.removeAllViews()
        gone.destroy()
    }

    /** A fresh web view for every page, so that nothing of the last one can be taken for it. */
    private fun next() {
        if (closed) return
        drop()
        val entry = pages.getOrNull(at) ?: return review()
        status.text = activity.getString(R.string.survey_progress, at + 1, pages.size)
        at++
        val chat = entry.key == CHAT
        var taken = false
        fun take() {
            if (taken) return
            taken = true
            waiting?.let(main::removeCallbacks)
            if (chat) talk() else collect(entry.key) { next() }
        }
        var broken = false
        val view = SteamWeb.create(
            activity,
            onLoading = { view, busy ->
                // The page's own scripts fill it after it is said to be loaded.
                if (!busy && !broken && view === web) main.postDelayed({ if (view === web) take() }, SETTLE)
            },
            onGone = { if (it === web) next() },
            onLink = { true },
            voice = chat,
            onError = { view, _ ->
                if (view === web && !taken) {
                    broken = true
                    taken = true
                    waiting?.let(main::removeCallbacks)
                    main.post { next() }
                }
            },
        )
        view.isFocusable = false
        web = view
        frame.addView(view, -1, -1)
        // Over the page, so that a touch does not reach it.
        frame.addView(View(activity).apply { isClickable = true }, -1, -1)
        waiting = Runnable { if (view === web) take() }.also { main.postDelayed(it, PATIENCE) }
        view.loadUrl(entry.address)
    }

    /** The chat takes a while to have its friends; then as it is, and with one friend's menu open. */
    private fun talk(tries: Int = 0) {
        val view = web ?: return
        view.evaluateJavascript("!!document.querySelector('$FRIEND')") { found ->
            if (view !== web) return@evaluateJavascript
            if (found != "true" && tries < CHAT_TRIES) {
                main.postDelayed({ if (view === web) talk(tries + 1) }, 1000)
                return@evaluateJavascript
            }
            collect(CHAT) {
                view.evaluateJavascript(MENU) { opened ->
                    if (view !== web) return@evaluateJavascript
                    if (opened != "true") return@evaluateJavascript next()
                    main.postDelayed({ if (view === web) collect("friend-menu") { next() } }, SETTLE)
                }
            }
        }
    }

    /** Reads Steam's style sheets for the names the page may keep, then takes its layout. */
    private fun collect(key: String, then: () -> Unit) {
        val view = web ?: return
        view.evaluateJavascript(SHEETS) { told ->
            if (view !== web) return@evaluateJavascript
            val addresses = strings(told).filter(::anyones)
            thread {
                val read = addresses.filterNot { synchronized(sheets) { it in sheets } }.map { it to names(fetch(it)) }
                main.post {
                    if (view !== web) return@post
                    synchronized(sheets) { read.forEach { sheets[it.first] = it.second } }
                    val known = HashSet(own)
                    addresses.forEach { known.addAll(sheets[it].orEmpty()) }
                    val script = "${SteamWeb.asset(activity, "dump.js")}(${JSONArray(known.toList())})"
                    view.evaluateJavascript(script) { result ->
                        if (view !== web) return@evaluateJavascript
                        val got = strings(result)
                        // Its first line is the size of the window alone.
                        if (got.size > 1) {
                            collected++
                            lines.add("""{"page":"$key"}""")
                            lines.addAll(got)
                        }
                        then()
                    }
                }
            }
        }
    }

    private fun strings(json: String?): List<String> = try {
        val array = JSONTokener(json.orEmpty()).nextValue() as? JSONArray
        if (array == null) emptyList() else List(array.length()) { array.optString(it) }
    } catch (e: JSONException) {
        emptyList()
    }

    /** A style sheet that anyone can have: asked for with no cookies, and only of Steam's own file hosts. */
    private fun anyones(address: String): Boolean {
        val at = Uri.parse(address)
        val host = at.host ?: return false
        val path = at.path.orEmpty()
        if (at.scheme != "https" || !path.endsWith(".css")) return false
        return host.endsWith(".steamstatic.com") || path.startsWith("/public/") && SteamWeb.isSteam(at)
    }

    private fun fetch(address: String): String = try {
        val connection = URL(address).openConnection() as HttpURLConnection
        try {
            connection.instanceFollowRedirects = false
            connection.connectTimeout = 10_000
            connection.readTimeout = 10_000
            if (connection.responseCode == 200) connection.inputStream.bufferedReader().use { it.readText() } else ""
        } finally {
            connection.disconnect()
        }
    } catch (e: IOException) {
        ""
    }

    private fun names(source: String) = NAME.findAll(source).map { it.groupValues[1] }.toList()

    /** All that will be sent, line by line, and only then the button that sends it. */
    private fun review() {
        drop()
        dialog?.dismiss()
        if (collected == 0) return activity.notice(activity.getString(R.string.survey_nothing))
        val version = activity.packageManager.getPackageInfo(activity.packageName, 0).versionName
        val about = "Deviant $version, Android ${Build.VERSION.RELEASE}, ${Build.MANUFACTURER} ${Build.MODEL}, " +
            "pages: $collected of ${pages.size}"
        val text = lines.joinToString("\n", postfix = "\n")
        val size = activity.size(text.toByteArray().size.toLong())
        val words = TextView(activity, null, 0, R.style.Note).apply {
            this.text = activity.getString(R.string.survey_ready, collected, pages.size, size) + "\n\n" + about
            setPadding(px(24), px(8), px(24), px(8))
        }
        val list = ListView(activity).apply {
            divider = null
            addHeaderView(words, null, false)
            adapter = object : ArrayAdapter<String>(activity, android.R.layout.simple_list_item_1, lines) {
                override fun getView(position: Int, convert: View?, parent: ViewGroup): View =
                    (convert as? TextView ?: TextView(activity).apply {
                        textSize = 11f
                        typeface = Typeface.MONOSPACE
                        setTextColor(activity.themed(R.attr.textMuted))
                        setPadding(px(24), 0, px(24), 0)
                    }).also { it.text = getItem(position) }
            }
        }
        AlertDialog.Builder(activity)
            .setTitle(R.string.survey_title)
            .setView(list)
            .setPositiveButton(R.string.report_send) { _, _ -> send(about, text) }
            .setNegativeButton(android.R.string.cancel, null)
            .showFullscreen()
            .setCanceledOnTouchOutside(false)
    }

    /** One report of its own, with the layout as one gzip file, the way pictures go. */
    private fun send(about: String, text: String) {
        val app = activity.applicationContext
        val spoken = Language.wrap(app)
        val address = app.getString(R.string.report_address)
        Toast.makeText(app, spoken.getString(R.string.report_sending), Toast.LENGTH_SHORT).show()
        thread {
            val number = try {
                val file = File(app.cacheDir, "steam-pages.gz")
                val stored = try {
                    GZIPOutputStream(file.outputStream()).use { it.write(text.toByteArray()) }
                    val packed = ReportFile(file, file.name, "application/gzip", file.length())
                    ReportFiles.upload(address, listOf(packed)) { _, _ -> }
                } finally {
                    // Sent or not, nothing of it stays on the phone.
                    file.delete()
                }
                stored?.let { ReportDialog.post(address, "Steam pages", "", about, it) }
            } catch (e: IOException) {
                null
            }
            main.post {
                val said = if (number != null) spoken.getString(R.string.report_sent, number) else spoken.getString(R.string.report_failed)
                Toast.makeText(app, said, Toast.LENGTH_LONG).show()
            }
        }
    }

    private companion object {
        const val CHAT = "chat"

        /** How long a loaded page is left to fill itself, and how long one is waited for at all. */
        const val SETTLE = 4000L
        const val PATIENCE = 30_000L
        const val CHAT_TRIES = 30

        const val FRIEND = ".friendsListContainer .friend"
        const val SHEETS = "Array.from(document.querySelectorAll('link[rel~=stylesheet]'), function (l) { return l.href; })"

        /** The event of a long touch on a friend: it opens their menu and does nothing else. */
        const val MENU = "(function () { var f = document.querySelector('$FRIEND'); if (!f) return false;" +
            " var b = f.getBoundingClientRect(); f.dispatchEvent(new MouseEvent('contextmenu', { bubbles: true," +
            " cancelable: true, view: window, button: 2, clientX: b.left + b.width / 2," +
            " clientY: b.top + b.height / 2 })); return true; })()"

        /** A class or an id as a style sheet writes it. */
        val NAME = Regex("""[.#](-?[A-Za-z_][A-Za-z0-9_-]*)""")
    }
}
