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

    /**
     * Keeps a page inside the screen. A page wider than the phone is laid out at its own width and
     * scaled down. Chat shows two panes, so it always gets room for both.
     */
    private fun fit(view: WebView) {
        val width = (view.width / view.resources.displayMetrics.density).toInt()
        if (width > 0) view.evaluateJavascript("($FIT)($width)", null)
    }

    private const val FIT = """function (screen) {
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
            var css = 'html { overflow-x: hidden !important } body { overflow-x: clip !important }';
            if (location.pathname.indexOf('/chat') === 0) css += '#global_header { display: none !important }';
            style.textContent = css;
            document.head.appendChild(style);
        }
        var width = Math.max(screen, location.pathname.indexOf('/chat') === 0 ? 480 : 0);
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
    fun create(context: Context, onLoading: (WebView, Boolean) -> Unit, onGone: (WebView) -> Unit) = WebView(context).apply {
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
        addOnLayoutChangeListener { view, left, _, right, _, oldLeft, _, oldRight, _ ->
            if (right - left != oldRight - oldLeft) fit(view as WebView)
        }
        webViewClient = object : WebViewClient() {
            override fun shouldOverrideUrlLoading(view: WebView, request: WebResourceRequest): Boolean {
                if (isSteam(request.url)) return false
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

            override fun onPageFinished(view: WebView, url: String?) {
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
