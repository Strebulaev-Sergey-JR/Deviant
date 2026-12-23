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
                onLoading(view, false)
            }

            override fun onRenderProcessGone(view: WebView, detail: RenderProcessGoneDetail): Boolean {
                onGone(view)
                return true
            }
        }
    }
}
