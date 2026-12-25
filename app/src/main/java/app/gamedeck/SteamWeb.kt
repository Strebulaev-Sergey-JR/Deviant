package app.gamedeck

import android.annotation.SuppressLint
import android.content.ActivityNotFoundException
import android.content.Context
import android.content.Intent
import android.graphics.Bitmap
import android.graphics.Color
import android.net.Uri
import android.webkit.CookieManager
import android.webkit.RenderProcessGoneDetail
import android.webkit.WebResourceRequest
import android.webkit.WebStorage
import android.webkit.WebView
import android.webkit.WebViewClient
import androidx.webkit.WebViewCompat
import androidx.webkit.WebViewFeature
import org.json.JSONObject

/** Steam's own pages. Only Steam addresses stay inside; everything else goes to the browser. */
object SteamWeb {
    private val domains = listOf("steampowered.com", "steamcommunity.com", "steam-chat.com")

    fun applyCookies(web: WebSession) {
        val manager = CookieManager.getInstance()
        for ((site, cookie) in web.cookies) manager.setCookie(site, cookie)
        manager.flush()
    }

    fun clear() {
        CookieManager.getInstance().removeAllCookies(null)
        CookieManager.getInstance().flush()
        WebStorage.getInstance().deleteAllData()
    }

    fun isSteam(url: Uri): Boolean {
        val host = url.host ?: return false
        return url.scheme == "https" && domains.any { host == it || host.endsWith(".$it") }
    }

    /** The app's look for Steam's pages, in the colours of the chosen theme: one script for every page. */
    private fun skin(context: Context): String {
        fun colour(attribute: Int): String {
            val value = context.themed(attribute)
            return "rgba(${Color.red(value)},${Color.green(value)},${Color.blue(value)},${Color.alpha(value) / 255f})"
        }
        val colors = JSONObject()
        for ((name, attribute) in COLOURS) colors.put(name, colour(attribute))
        val config = JSONObject()
            .put("colors", colors)
            .put("css", asset(context, "skin.css"))
            .put("back", context.getString(R.string.back))
            // The app has a bar and tabs of its own, so Steam's header goes.
            .put("shell", true)
        return "${asset(context, "skin.js")}($config);"
    }

    private val COLOURS = listOf(
        "bg" to R.attr.bgBottom,
        "card" to R.attr.card,
        "high" to R.attr.cardHigh,
        "edge" to R.attr.cardEdge,
        "text" to R.attr.text,
        "muted" to R.attr.textMuted,
        "accent" to R.attr.accent,
        "on-accent" to R.attr.onAccent,
        "soft" to R.attr.accentSoft,
    )

    fun asset(context: Context, name: String) = context.assets.open("steam/$name").bufferedReader().use { it.readText() }

    /** Keeps the page inside the screen; see fit.js. */
    private fun fit(view: WebView) {
        val width = (view.width / view.resources.displayMetrics.density).toInt()
        // Steam's own chat shows two panes, so as Steam sends it, it gets room for both.
        val chat = if (Look.steamOriginal(view.context)) 480 else 0
        if (width > 0) view.evaluateJavascript("${asset(view.context, "fit.js")}($width, $chat)", null)
    }

    /**
     * Steam's chat lets one talk only in the browsers it names, and this phone's web view is not one
     * of them by name, though it is that very engine: for the chat it goes by the browser's name.
     */
    private fun asChrome(agent: String): String {
        val version = Regex("Chrome/(\\d+)").find(agent)?.groupValues?.get(1) ?: return agent
        return "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/$version.0.0.0 Safari/537.36"
    }

    @SuppressLint("SetJavaScriptEnabled")
    fun create(
        context: Context,
        onLoading: (WebView, Boolean) -> Unit,
        onGone: (WebView) -> Unit,
        /** The page has something to show, though it may still be loading. */
        onShown: (WebView) -> Unit = {},
        /** True for a link the app answers with a screen of its own. */
        onLink: (Uri) -> Boolean = { false },
        /** Who answers when a page wants a file or the microphone. */
        asks: WebAsks? = null,
        /** Steam's chat: it may be talked in. */
        voice: Boolean = false,
    ) = WebView(context).apply {
        setBackgroundColor(Color.parseColor("#1B2838"))
        settings.javaScriptEnabled = true
        settings.domStorageEnabled = true
        settings.allowFileAccess = false
        settings.allowContentAccess = false
        // Honour the page's own viewport, so Steam lays itself out for the phone's width.
        settings.useWideViewPort = true
        settings.loadWithOverviewMode = true
        // The phone's font size setting would push Steam's fixed layouts off the screen.
        settings.textZoom = 100
        settings.builtInZoomControls = true
        settings.displayZoomControls = false
        if (voice) {
            settings.userAgentString = asChrome(settings.userAgentString)
            // The others' voices start by themselves.
            settings.mediaPlaybackRequiresUserGesture = false
        }
        if (asks != null) webChromeClient = asks.chrome()
        val tap = if (voice) asset(context, "voice.js") else null
        val origins = domains.flatMap { setOf("https://$it", "https://*.$it") }.toSet()
        val tapEarly = tap != null && WebViewFeature.isFeatureSupported(WebViewFeature.DOCUMENT_START_SCRIPT)
        if (tapEarly) WebViewCompat.addDocumentStartJavaScript(this, tap!!, origins)
        val skin = if (Look.steamOriginal(context)) null else skin(context)
        // Before the page's own scripts where the phone's web engine can do that, so that Steam's look never shows.
        val early = skin != null && WebViewFeature.isFeatureSupported(WebViewFeature.DOCUMENT_START_SCRIPT)
        if (early) WebViewCompat.addDocumentStartJavaScript(this, skin!!, origins)
        addOnLayoutChangeListener { view, left, _, right, _, oldLeft, _, oldRight, _ ->
            if (right - left != oldRight - oldLeft) fit(view as WebView)
        }
        webViewClient = object : WebViewClient() {
            override fun shouldOverrideUrlLoading(view: WebView, request: WebResourceRequest): Boolean {
                if (isSteam(request.url)) return request.isForMainFrame && request.hasGesture() && onLink(request.url)
                if (request.isForMainFrame && request.url.scheme == "https") {
                    try {
                        view.context.startActivity(Intent(Intent.ACTION_VIEW, request.url))
                    } catch (e: ActivityNotFoundException) {
                        return true
                    }
                }
                return true
            }

            override fun onPageStarted(view: WebView, url: String?, favicon: Bitmap?) {
                onLoading(view, true)
            }

            override fun onPageCommitVisible(view: WebView, url: String?) {
                if (skin != null && !early) view.evaluateJavascript(skin, null)
                if (tap != null && !tapEarly) view.evaluateJavascript(tap, null)
                fit(view)
                onShown(view)
            }

            override fun onPageFinished(view: WebView, url: String?) {
                if (skin != null && !early) view.evaluateJavascript(skin, null)
                fit(view)
                onLoading(view, false)
            }

            override fun onRenderProcessGone(view: WebView, detail: RenderProcessGoneDetail): Boolean {
                onGone(view)
                return true
            }
        }
    }
}
