package app.gamedeck.steam

import android.net.Uri
import android.view.View
import android.webkit.WebView
import android.widget.FrameLayout
import android.widget.ProgressBar
import app.gamedeck.R
import app.gamedeck.SteamWeb
import app.gamedeck.WebSession
import app.gamedeck.px

/**
 * What stays Steam's own website: signing in, paying, the market, discussions, the inventory, and
 * ([voice]) Steam's chat, which is where talking by voice is.
 */
open class WebScreen(
    page: SteamPage,
    private var address: String,
    override val title: String?,
    private val voice: Boolean = false,
    override val apart: Boolean = false,
) : Screen(page) {
    private val frame = FrameLayout(page.activity)
    protected var web: WebView? = null
        private set
    private val panel = Panel(page.activity, frame, false, { !voice && (web?.scrollY ?: 0) == 0 }, ::reload)
    private val progress = ProgressBar(page.activity, null, android.R.attr.progressBarStyleHorizontal).apply {
        isIndeterminate = true
        visibility = View.GONE
    }
    override val view = FrameLayout(page.activity).apply {
        addView(panel.view, -1, -1)
        addView(progress, FrameLayout.LayoutParams(-1, px(4)))
    }

    override fun shown() {
        web?.onResume() ?: open()
    }

    override fun hidden() {
        // A talk goes on while other things are looked at.
        if (!busy) web?.onPause()
    }

    override fun back(): Boolean {
        val shown = web?.takeIf { it.canGoBack() } ?: return false
        shown.goBack()
        return true
    }

    override fun top() {
        web?.scrollTo(0, 0)
    }

    fun go(next: String) {
        address = next
        web?.let { load(it) } ?: open()
    }

    private fun reload() {
        web?.takeIf { panel.filled }?.reload() ?: open()
    }

    private fun open() {
        web?.let { load(it); return }
        val next = SteamWeb.create(
            page.activity,
            onLoading = { view, busy ->
                progress.visibility = if (busy) View.VISIBLE else View.GONE
                if (!busy) {
                    show(view)
                    loaded(view)
                }
            },
            // The engine under the page died: said, with a way to try again.
            onGone = {
                destroy()
                panel.failed(R.string.error_steam)
            },
            onShown = ::show,
            onLink = ::link,
            asks = page.asks,
            voice = voice,
        )
        web = next
        frame.addView(next, -1, -1)
        load(next)
    }

    /** The page has finished loading. */
    protected open fun loaded(view: WebView) {}

    private fun show(view: WebView) {
        if (view === web && view.url != null) panel.ready()
    }

    /** Some of what Steam links to, the app has a screen of its own for. */
    private fun link(to: Uri): Boolean {
        if (to.path.orEmpty().startsWith("/chat")) {
            if (voice) return false
            page.chatPage()
            return true
        }
        val app = SteamPage.appOf(to) ?: return false
        val from = web?.url?.let(Uri::parse)
        // The age check sends on to the game it was asked about.
        if (from != null && (SteamPage.appOf(from) == app || from.path.orEmpty().contains("agecheck"))) return false
        page.product(app)
        return true
    }

    private fun load(into: WebView) {
        panel.busy()
        into.stopLoading()
        page.ask({ if (page.signedOut) null else WebSession.get(page.activity, page.session) }) { result ->
            if (into !== web) return@ask
            result.onSuccess {
                if (it != null) SteamWeb.applyCookies(it)
                into.loadUrl(address)
            }.onFailure {
                destroy()
                panel.failed(page.describe(it))
            }
        }
    }

    override fun destroy() {
        val gone = web ?: return
        // Where it was is where it comes back to.
        gone.url?.takeIf { it.startsWith("https://") }?.let { address = it }
        web = null
        frame.removeView(gone)
        gone.destroy()
        panel.reset()
        progress.visibility = View.GONE
    }
}
