package app.gamedeck.stores

import android.annotation.SuppressLint
import android.app.Activity
import android.app.AlertDialog
import android.content.ActivityNotFoundException
import android.content.Context
import android.content.Intent
import android.graphics.Bitmap
import android.net.Uri
import android.os.Build
import android.os.Bundle
import android.view.View
import android.webkit.CookieManager
import android.webkit.WebResourceError
import android.webkit.WebResourceRequest
import android.webkit.WebView
import android.webkit.WebViewClient
import android.widget.FrameLayout
import android.widget.TextView
import android.window.OnBackInvokedDispatcher
import app.gamedeck.Language
import app.gamedeck.Look
import app.gamedeck.R
import app.gamedeck.goFullscreen
import app.gamedeck.showFullscreen
import app.gamedeck.stores.epic.EpicAccount
import app.gamedeck.stores.gog.GogAccount
import org.json.JSONObject
import org.json.JSONTokener
import kotlin.concurrent.thread

/**
 * Signing in to Epic or GOG on the store's own page. The app takes the one-time code the page is sent
 * on with, never the password, and logs neither the code nor any address.
 */
class StoreSignInActivity : Activity() {
    private lateinit var store: Store
    private var web: WebView? = null
    private var popups: Popups? = null

    /** Whether a code is being turned into an account. */
    private var working = false

    /** Whether GOG's website has been signed in, after which the app asks for its own code. */
    private var siteDone = false

    override fun attachBaseContext(base: Context) = super.attachBaseContext(Language.wrap(base))

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        Look.apply(this)
        store = Store.entries.firstOrNull { it.key == intent.getStringExtra(STORE) && it != Store.STEAM && it != Store.LOCAL } ?: return finish()
        setContentView(R.layout.activity_store_sign_in)
        findViewById<TextView>(R.id.store_sign_in_title).text = getString(R.string.store_sign_in_title, store.fullName(this))
        findViewById<View>(R.id.store_sign_in_back).setOnClickListener { back() }
        findViewById<View>(R.id.store_sign_in_retry).setOnClickListener { open() }
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
            onBackInvokedDispatcher.registerOnBackInvokedCallback(OnBackInvokedDispatcher.PRIORITY_DEFAULT) { back() }
        }
        open()
    }

    private fun back() {
        if (!working && popups?.back() == true) return
        val web = web
        if (web != null && !working && web.canGoBack()) web.goBack() else finish()
    }

    @Deprecated("Only called below Android 13")
    override fun onBackPressed() = back()

    override fun onWindowFocusChanged(hasFocus: Boolean) {
        super.onWindowFocusChanged(hasFocus)
        if (hasFocus) goFullscreen()
    }

    override fun onDestroy() {
        popups?.clear()
        web?.destroy()
        web = null
        super.onDestroy()
    }

    private fun say(words: Int?, retry: Boolean = false) {
        findViewById<View>(R.id.store_sign_in_state).visibility = if (words == null) View.GONE else View.VISIBLE
        if (words != null) findViewById<TextView>(R.id.store_sign_in_words).setText(words)
        findViewById<View>(R.id.store_sign_in_retry).visibility = if (retry) View.VISIBLE else View.GONE
        findViewById<View>(R.id.store_sign_in_busy).visibility = if (words != null && !retry) View.VISIBLE else View.GONE
    }

    private fun open() {
        working = false
        siteDone = false
        say(null)
        popups?.clear()
        val view = web ?: WebView(this).also { view ->
            prepare(view)
            val frame = findViewById<FrameLayout>(R.id.store_sign_in_frame)
            frame.addView(view, 0, FrameLayout.LayoutParams(-1, -1))
            // Signing in with another account opens a window that answers to this page.
            popups = Popups(frame, ::prepare) { top ->
                findViewById<TextView>(R.id.store_sign_in_host).text = (top ?: view).url?.let { Uri.parse(it).host }
            }.also { view.webChromeClient = it }
            web = view
        }
        // GOG: the website first, so that the store's tab is signed in as well, with one password.
        view.loadUrl(if (store == Store.GOG) GogAccount.SITE_SIGN_IN else EpicAccount.loginAddress)
    }

    @SuppressLint("SetJavaScriptEnabled")
    private fun prepare(view: WebView) {
        view.settings.javaScriptEnabled = true
        view.settings.domStorageEnabled = true
        view.settings.allowFileAccess = false
        view.settings.allowContentAccess = false
        view.settings.useWideViewPort = true
        view.settings.loadWithOverviewMode = true
        view.settings.textZoom = 100
        view.webViewClient = client
        Popups.allow(view)
    }

    private val client = object : WebViewClient() {
        override fun shouldOverrideUrlLoading(view: WebView, request: WebResourceRequest): Boolean {
            if (gogCode(request.url)) return true
            val scheme = request.url.scheme
            if (scheme == "https") return false
            // Such as a letter to the store's help.
            if (scheme == "mailto") {
                try {
                    startActivity(Intent(Intent.ACTION_VIEW, request.url))
                } catch (e: ActivityNotFoundException) {
                    return true
                }
            }
            return true
        }

        override fun onPageStarted(view: WebView, url: String?, favicon: Bitmap?) {
            val at = url?.let(Uri::parse) ?: return
            // Whose page a password is typed into.
            findViewById<TextView>(R.id.store_sign_in_host).text = at.host
            if (gogCode(at)) view.stopLoading()
            else if (store == Store.GOG && !siteDone && at.host == SITE) say(R.string.store_signing_in)
        }

        override fun onPageFinished(view: WebView, url: String?) {
            val at = url?.let(Uri::parse) ?: return
            if (store == Store.GOG) {
                if (!siteDone && at.host == SITE) {
                    siteDone = true
                    CookieManager.getInstance().flush()
                    view.loadUrl(GogAccount.loginAddress)
                } else if (siteDone && at.host == "login.gog.com" && !working) {
                    // It asks for the password once more: the page is the player's to fill in.
                    say(null)
                }
                return
            }
            if (store != Store.EPIC || at.host != "www.epicgames.com" || at.path != "/id/api/redirect") return
            view.evaluateJavascript("document.body.innerText") { epicCode(it) }
        }

        override fun onReceivedError(view: WebView, request: WebResourceRequest, error: WebResourceError) {
            if (request.isForMainFrame && !working) say(R.string.error_network, retry = true)
        }
    }

    /** GOG sends the code in the address of a page that is not to be loaded. */
    private fun gogCode(at: Uri): Boolean {
        if (store != Store.GOG || at.scheme != "https" || at.host != "embed.gog.com" || at.path != "/on_login_success") return false
        val code = at.getQueryParameter("code") ?: return false
        finishWith { GogAccount.signIn(applicationContext, code) }
        return true
    }

    /** Epic writes the code on the page, which [said] quotes. */
    private fun epicCode(said: String) {
        val body = try {
            val text = JSONTokener(said).nextValue() as String
            JSONObject(text.substring(text.indexOf('{'), text.lastIndexOf('}') + 1))
        } catch (e: Exception) {
            return
        }
        EpicAccount.agreement(body)?.let { return ask(it) }
        val code = if (body.isNull("authorizationCode")) "" else body.optString("authorizationCode")
        if (code.isNotEmpty()) finishWith { EpicAccount.signIn(applicationContext, code) }
    }

    private fun finishWith(signIn: () -> Unit) {
        if (working) return
        working = true
        say(R.string.store_signing_in)
        thread(name = "store-sign-in") {
            val done = runCatching(signIn)
            runOnUiThread {
                if (isDestroyed) return@runOnUiThread
                val why = done.exceptionOrNull()
                when (why) {
                    null -> {
                        // The store's website goes on from this sign-in, also after the app has been closed.
                        CookieManager.getInstance().flush()
                        setResult(RESULT_OK, Intent().putExtra(STORE, store.key))
                        finish()
                    }
                    is EpicAccount.Agreement -> ask(why)
                    else -> say(R.string.store_sign_in_failed, retry = true)
                }
            }
        }
    }

    /** Epic wants something agreed to first: its own page for that, or the player's word here. */
    private fun ask(agreement: EpicAccount.Agreement) {
        working = false
        if (agreement.page.startsWith("https://")) {
            say(null)
            web?.loadUrl(agreement.page)
            // Once it is agreed to there, the sign-in is begun anew.
            say(R.string.epic_agreement, retry = true)
            findViewById<View>(R.id.store_sign_in_state).setOnClickListener { say(null) }
            return
        }
        if (agreement.continuation.isEmpty()) return say(R.string.store_sign_in_failed, retry = true)
        fun read(address: String) = runCatching { startActivity(Intent(Intent.ACTION_VIEW, Uri.parse(address))) }
        AlertDialog.Builder(this)
            .setMessage(
                getString(R.string.epic_agreement) + "\n\nhttps://legal.epicgames.com/store/eula\n" +
                    "https://legal.epicgames.com/privacy-policy",
            )
            .setPositiveButton(R.string.epic_agreement_accept) { _, _ ->
                say(R.string.store_signing_in)
                thread(name = "store-agree") {
                    val done = runCatching { EpicAccount.agree(agreement) }
                    runOnUiThread {
                        if (isDestroyed) return@runOnUiThread
                        if (done.isSuccess) open() else say(R.string.store_sign_in_failed, retry = true)
                    }
                }
            }
            .setNeutralButton(R.string.epic_agreement_read) { _, _ ->
                read("https://legal.epicgames.com/store/eula")
                say(R.string.epic_agreement, retry = true)
            }
            .setNegativeButton(android.R.string.cancel) { _, _ -> finish() }
            .setCancelable(false)
            .showFullscreen()
    }

    companion object {
        const val STORE = "store"
        private const val SITE = "www.gog.com"

        /** The result says which store was signed in to under [STORE]. */
        fun intent(context: Context, store: Store): Intent =
            Intent(context, StoreSignInActivity::class.java).putExtra(STORE, store.key)
    }
}
