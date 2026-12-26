package app.gamedeck.steam

import android.os.Handler
import android.os.Looper
import android.view.View
import android.webkit.WebView
import android.widget.FrameLayout
import app.gamedeck.R
import app.gamedeck.SteamWeb
import app.gamedeck.themed
import app.gamedeck.toast
import org.json.JSONObject

/**
 * Steam's chat with all it can do: talking by voice with a friend or in a group's channel, group
 * chats, pictures and stickers. While the microphone is held, the screen and its page stay as they
 * are, whatever else is opened.
 */
class VoiceScreen(page: SteamPage) :
    WebScreen(page, "${SteamPage.COMMUNITY}/chat/", page.activity.getString(R.string.steam_chat_site), voice = true),
    Voice.Line {
    private val handler = Handler(Looper.getMainLooper())
    private var talking = false
    private var silent = 0

    /** Whether the microphone has been in use since the page was given it. */
    private var live = false

    /** The friend to go to once the chat is up, and whether to call them. */
    private var wanted: Pair<Long, Boolean>? = null

    /** The group to go to once the chat is up. */
    private var group: String? = null

    /** Who was called from the app, for the call's screen and notification to name, and to call again. */
    private var called: String? = null
    private var callee = 0L

    /** From the call being placed until the talk has the microphone. */
    private var ringing = false

    /** The app's own screen of the call, over Steam's page of it. */
    private var cover: View? = null
    private var call: CallView? = null

    private val givenUp = Runnable { failed() }

    override val busy get() = talking || ringing

    fun friend(id: Long, call: Boolean, name: String?) {
        wanted = id to call
        if (call) {
            called = name
            callee = id
            if (!talking) ring()
        }
        web?.takeIf { it.progress == 100 }?.let(::loaded)
    }

    fun group(name: String) {
        group = name
        web?.takeIf { it.progress == 100 }?.let(::loaded)
    }

    /** The app's screen of the call is there from the first moment, not Steam's page. */
    private fun ring() {
        ringing = true
        cover()
        handler.removeCallbacks(givenUp)
        handler.postDelayed(givenUp, PATIENCE)
    }

    override fun loaded(view: WebView) {
        if (view.url?.contains("/chat") != true) return
        group?.let {
            group = null
            view.evaluateJavascript("${SteamWeb.asset(view.context, "group.js")}(${JSONObject.quote(it)})", null)
        }
        val (id, call) = wanted ?: return
        wanted = null
        view.evaluateJavascript("${SteamWeb.asset(view.context, "ring.js")}(${id - FIRST_ACCOUNT}, $call)", null)
    }

    override fun broke() {
        if (ringing) failed()
    }

    /** The microphone was not allowed. */
    fun refused() {
        if (ringing) failed()
    }

    private fun failed() {
        ringing = false
        wanted = null
        handler.removeCallbacks(givenUp)
        if (!view.isAttachedToWindow) page.activity.toast(R.string.call_failed)
        cover()
        call?.fail(::again)
    }

    /** The call anew, on a page fetched anew. */
    private fun again() {
        val id = callee
        val name = called
        destroy()
        friend(id, true, name)
        shown()
    }

    /** The microphone was given to the page. */
    fun heard() {
        silent = 0
        if (!talking) {
            talking = true
            live = false
            ringing = false
            handler.removeCallbacks(givenUp)
            // A call that was made from a game makes way.
            val old = Voice.line
            Voice.line = this
            old?.leave()
            Voice.start(page.activity.applicationContext, called)
            cover()
            handler.postDelayed(::listen, EVERY)
        }
    }

    private fun listen() {
        if (!talking) return
        val shown = web ?: return over()
        shown.evaluateJavascript("!!(window.__dvTalking && window.__dvTalking())") { answer ->
            if (answer == "true") live = true
            silent = if (answer == "true") 0 else silent + 1
            // A moment of quiet is the microphone being changed, not the talk ending.
            if (silent < 4) {
                handler.postDelayed(::listen, EVERY)
                return@evaluateJavascript
            }
            // A microphone that was given and never used is a call that did not come about.
            val lost = talking && !live && callee != 0L
            over()
            if (lost) failed() else callee = 0
        }
    }

    private fun cover() {
        uncover()
        val shade = FrameLayout(page.activity)
        val shown = CallView(shade, page = ::uncover, calling = if (callee == 0L) null else called.orEmpty(), over = ::dismissed)
        shade.setBackgroundColor(
            if (talking) page.activity.getColor(R.color.shade) else page.activity.themed(R.attr.bgBottom),
        )
        shade.isClickable = true
        shade.addView(shown.view)
        overlay(shade)
        cover = shade
        call = shown
    }

    private fun uncover() {
        cover?.let { (it.parent as? FrameLayout)?.removeView(it) }
        cover = null
        call = null
    }

    /** The call's screen was closed with no talk going on: the call is given up. */
    private fun dismissed() {
        if (!talking) leave()
    }

    /**
     * Out of a conversation to the list first. Only the page knows which of the two is shown, and it
     * answers a moment later.
     */
    override fun back(): Boolean {
        val shown = web ?: return false
        if (cover != null) return false
        shown.evaluateJavascript("!!(window.__dvBack && window.__dvBack())") { answer ->
            if (answer == "true") return@evaluateJavascript
            if (shown === web && shown.canGoBack()) shown.goBack() else page.pop(this)
        }
        return true
    }

    override fun mute(on: Boolean) {
        web?.evaluateJavascript("window.__dvMute && window.__dvMute($on)", null)
    }

    override fun leave() {
        ringing = false
        callee = 0
        wanted = null
        handler.removeCallbacks(givenUp)
        destroy()
        page.voiceEnded()
    }

    private fun over() {
        if (!talking) return
        talking = false
        uncover()
        // Where another has the microphone by now, its talk is not stopped with this one.
        if (Voice.line === this) {
            Voice.line = null
            Voice.stop(page.activity.applicationContext)
        }
    }

    override fun destroy() {
        over()
        uncover()
        super.destroy()
    }

    private companion object {
        const val EVERY = 2000L

        /** How long a call may take to get going, a little over how long the page is looked for. */
        const val PATIENCE = 50_000L

        /** What Steam adds to an account's number to make its identifier. */
        const val FIRST_ACCOUNT = 76561197960265728L
    }
}
