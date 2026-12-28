package app.gamedeck.stores

import android.annotation.SuppressLint
import android.app.Activity
import android.content.ActivityNotFoundException
import android.content.Intent
import android.graphics.Bitmap
import android.net.Uri
import android.view.View
import android.webkit.RenderProcessGoneDetail
import android.webkit.WebResourceError
import android.webkit.WebResourceRequest
import android.webkit.WebView
import android.webkit.WebViewClient
import android.widget.FrameLayout
import android.widget.ProgressBar
import android.widget.TextView
import app.gamedeck.R
import app.gamedeck.SteamWeb
import app.gamedeck.stores.gog.GogAccount
import app.gamedeck.toast

/**
 * The website of Epic or of GOG, as the store made it, signed in as at the sign-in. Only the store's
 * own addresses stay inside. It costs much memory, so it is given up before a game starts.
 */
class StorePage(
    private val activity: Activity,
    /** The player has left a store's site, where something may have been bought. */
    private val left: (Store) -> Unit,
) {
    private val root: View = activity.findViewById(R.id.store_page)
    private val frame: FrameLayout = activity.findViewById(R.id.store_frame)
    private val host: TextView = activity.findViewById(R.id.store_host)
    private val progress: ProgressBar = activity.findViewById(R.id.store_progress)
    private val failed: View = activity.findViewById(R.id.store_failed)
    private var web: WebView? = null
    private var popups: Popups? = null
    private var store: Store? = null

    /** Whether the site has been on view since the library was last read. */
    private var seen = false

    /** While GOG's website is being signed in without a word to the player. */
    private var signingIn = false

    init {
        activity.findViewById<View>(R.id.store_retry).setOnClickListener {
            failed.visibility = View.GONE
            web?.reload() ?: store?.let(::open)
        }
    }

    fun show(next: Store) {
        if (next != store) drop()
        store = next
        root.visibility = View.VISIBLE
        seen = true
        activity.findViewById<TextView>(R.id.store_title).text = next.fullName(activity)
        web?.onResume() ?: open(next)
    }

    fun hide() {
        if (root.visibility != View.VISIBLE) return
        root.visibility = View.GONE
        web?.onPause()
        if (seen) store?.let(left)
        seen = false
    }

    /** False when the site has nowhere of its own to go back to. */
    fun back(): Boolean {
        if (popups?.back() == true) return true
        val web = web?.takeIf { it.canGoBack() } ?: return false
        web.goBack()
        return true
    }

    fun drop() {
        val gone = web ?: return
        web = null
        popups?.clear()
        popups = null
        frame.removeView(gone)
        gone.destroy()
        progress.visibility = View.GONE
        failed.visibility = View.GONE
    }

    private fun own(at: Uri): Boolean {
        val domain = if (store == Store.GOG) "gog.com" else "epicgames.com"
        val host = at.host ?: return false
        return at.scheme == "https" && (host == domain || host.endsWith(".$domain"))
    }

    @SuppressLint("SetJavaScriptEnabled")
    private fun prepare(view: WebView) {
        view.settings.javaScriptEnabled = true
        view.settings.domStorageEnabled = true
        view.settings.allowFileAccess = false
        view.settings.allowContentAccess = false
        // The site lays itself out for the phone's width.
        view.settings.useWideViewPort = true
        view.settings.loadWithOverviewMode = true
        view.settings.textZoom = 100
        view.settings.builtInZoomControls = true
        view.settings.displayZoomControls = false
        Popups.allow(view)
    }

    /** A window the site opened: a sign-in or a payment elsewhere, which has to stay inside to answer. */
    private fun preparePopup(view: WebView) {
        prepare(view)
        view.webViewClient = object : WebViewClient() {
            override fun shouldOverrideUrlLoading(view: WebView, request: WebResourceRequest) = request.url.scheme != "https"

            override fun onPageStarted(view: WebView, url: String?, favicon: Bitmap?) {
                host.text = url?.let { Uri.parse(it).host }
            }
        }
    }

    private fun open(store: Store) {
        val view = WebView(activity)
        prepare(view)
        view.webViewClient = object : WebViewClient() {
            override fun shouldOverrideUrlLoading(view: WebView, request: WebResourceRequest): Boolean {
                val to = request.url
                if (own(to)) return false
                // What a page holds inside itself, such as a card's form, stays where it is.
                if (!request.isForMainFrame) return to.scheme != "https"
                when (to.scheme) {
                    "https", "http", "mailto" -> SteamWeb.leave(activity, to)
                    "com.epicgames.launcher", "goggalaxy" -> activity.toast(R.string.store_needs_pc)
                    else -> try {
                        activity.startActivity(Intent(Intent.ACTION_VIEW, to))
                    } catch (e: ActivityNotFoundException) {
                        activity.toast(R.string.web_no_app)
                    }
                }
                return true
            }

            override fun onPageStarted(view: WebView, url: String?, favicon: Bitmap?) {
                progress.visibility = View.VISIBLE
                failed.visibility = View.GONE
                host.text = url?.let { Uri.parse(it).host }
            }

            override fun onPageFinished(view: WebView, url: String?) {
                if (signingIn) {
                    val at = url?.let { Uri.parse(it).host }
                    // Its sign-in page may still go on by itself. Where it stays, it asks for the password:
                    // then the store is shown, and its own button signs in.
                    if (at == "login.gog.com") {
                        view.postDelayed({
                            if (signingIn && web === view) {
                                signingIn = false
                                view.loadUrl(GOG)
                            }
                        }, ANSWER)
                        return
                    }
                    signingIn = false
                    view.clearHistory()
                }
                progress.visibility = View.GONE
            }

            override fun onReceivedError(view: WebView, request: WebResourceRequest, error: WebResourceError) {
                if (request.isForMainFrame) failed.visibility = View.VISIBLE
            }

            override fun onRenderProcessGone(view: WebView, detail: RenderProcessGoneDetail): Boolean {
                drop()
                failed.visibility = View.VISIBLE
                return true
            }
        }
        web = view
        frame.addView(view, 0, FrameLayout.LayoutParams(-1, -1))
        popups = Popups(frame, ::preparePopup) { top -> host.text = (top ?: view).url?.let { Uri.parse(it).host } }
            .also { view.webChromeClient = it }
        // GOG's website has a sign-in of its own, which the one made in the app answers without asking.
        signingIn = store == Store.GOG && StoreAccounts.connected(activity, store)
        view.loadUrl(if (signingIn) GogAccount.SITE_SIGN_IN else if (store == Store.GOG) GOG else "https://store.epicgames.com/")
    }

    private companion object {
        const val GOG = "https://www.gog.com/"

        /** How long GOG's sign-in page is given to go on by itself. */
        const val ANSWER = 5000L
    }
}
