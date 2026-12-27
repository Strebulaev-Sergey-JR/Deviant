package app.gamedeck.stores

import android.os.Message
import android.webkit.WebChromeClient
import android.webkit.WebView
import android.widget.FrameLayout

/**
 * The windows a store's page opens over itself: signing in with another account, and some ways of
 * paying. Such a window answers to the page that opened it, so it must be a window of its own: put in
 * the page's own place it ends as an empty white one.
 */
class Popups(
    private val frame: FrameLayout,
    /** Gives a new window the settings and the client of its kind. */
    private val prepare: (WebView) -> Unit,
    /** The window on top has changed; null when only the page is left. */
    private val changed: (WebView?) -> Unit = {},
) : WebChromeClient() {
    private val open = ArrayList<WebView>()

    override fun onCreateWindow(view: WebView, isDialog: Boolean, isUserGesture: Boolean, resultMsg: Message): Boolean {
        val window = WebView(view.context)
        prepare(window)
        window.webChromeClient = this
        // Right over the page that asked, and under what the app says over both.
        frame.addView(window, frame.indexOfChild(view) + 1, FrameLayout.LayoutParams(-1, -1))
        open += window
        (resultMsg.obj as WebView.WebViewTransport).webView = window
        resultMsg.sendToTarget()
        changed(window)
        return true
    }

    override fun onCloseWindow(window: WebView) {
        if (!open.remove(window)) return
        frame.removeView(window)
        window.destroy()
        changed(open.lastOrNull())
    }

    /** "Back": out of the window on top, if there is one. */
    fun back(): Boolean {
        val top = open.lastOrNull() ?: return false
        if (top.canGoBack()) top.goBack() else onCloseWindow(top)
        return true
    }

    fun clear() = open.toList().forEach(::onCloseWindow)

    companion object {
        /** Lets [view] open them. */
        fun allow(view: WebView) {
            view.settings.setSupportMultipleWindows(true)
            view.settings.javaScriptCanOpenWindowsAutomatically = true
        }
    }
}
