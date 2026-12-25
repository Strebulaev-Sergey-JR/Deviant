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

    private fun isSteam(url: Uri): Boolean {
        val host = url.host ?: return false
        return url.scheme == "https" && domains.any { host == it || host.endsWith(".$it") }
    }

    /** The app's look for Steam's pages, in the colours of the chosen theme: one script for every page. */
    private fun skin(context: Context): String {
        fun colour(attribute: Int): String {
            val value = context.themed(attribute)
            return "rgba(${Color.red(value)},${Color.green(value)},${Color.blue(value)},${Color.alpha(value) / 255f})"
        }
        fun file(name: String) = context.assets.open("steam/$name").bufferedReader().use { it.readText() }
        val colors = JSONObject()
        for ((name, attribute) in COLOURS) colors.put(name, colour(attribute))
        val config = JSONObject()
            .put("colors", colors)
            .put("css", file("skin.css"))
            .put("back", context.getString(R.string.back))
            // The app has a bar and tabs of its own, so Steam's header goes.
            .put("shell", true)
        return "${file("skin.js")}($config);"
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

    /**
     * Keeps a page inside the screen. A page wider than the phone is laid out at its own width and
     * scaled down. Steam's own chat shows two panes, so as Steam
     * sends it, it gets room for both; in the app's look it shows one at a time.
     */
    private fun fit(view: WebView) {
        val width = (view.width / view.resources.displayMetrics.density).toInt()
        val chat = if (Look.steamOriginal(view.context)) 480 else 0
        if (width > 0) view.evaluateJavascript("($FIT)($width, $chat)", null)
    }

    private const val FIT = """function (screen, chat) {
        var page = document.documentElement;
        if (!document.head) return;
        var meta = document.querySelector('meta[name=viewport]');
        if (!meta) {
            meta = document.createElement('meta');
            meta.name = 'viewport';
            document.head.appendChild(meta);
        }
        if (!document.getElementById('gamedeck-fit')) {
            var style = document.createElement('style');
            style.id = 'gamedeck-fit';
            style.textContent = 'html { overflow-x: hidden !important } body { overflow-x: clip !important }';
            document.head.appendChild(style);
        }
        var width = Math.max(screen, location.pathname.indexOf('/chat') === 0 ? chat : 0);
        function apply() {
            var scale = screen / width;
            meta.content = 'width=' + width + ', initial-scale=' + scale + ', minimum-scale=' + scale;
        }
        function grow() {
            var needed = Math.min(page.scrollWidth, 1100);
            if (needed > width + 2) {
                width = needed;
                apply();
            }
        }
        apply();
        [300, 1500, 4000].forEach(function (delay) { setTimeout(grow, delay); });
    }"""

    @SuppressLint("SetJavaScriptEnabled")
    fun create(
        context: Context,
        onLoading: (WebView, Boolean) -> Unit,
        onGone: (WebView) -> Unit,
        /** The page has something to show, though it may still be loading. */
        onShown: (WebView) -> Unit = {},
        /** True for a link the app answers with a screen of its own. */
        onLink: (Uri) -> Boolean = { false },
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
        val skin = if (Look.steamOriginal(context)) null else skin(context)
        // Before the page's own scripts where the phone's web engine can do that, so that Steam's look never shows.
        val early = skin != null && WebViewFeature.isFeatureSupported(WebViewFeature.DOCUMENT_START_SCRIPT)
        if (early) WebViewCompat.addDocumentStartJavaScript(this, skin!!, domains.flatMap { setOf("https://$it", "https://*.$it") }.toSet())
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
