package app.gamedeck.steam

import android.os.Handler
import android.os.Looper
import android.webkit.WebView
import app.gamedeck.R
import app.gamedeck.SteamWeb

/**
 * Steam's chat with all it can do: talking by voice with a friend or in a group's channel, group
 * chats, pictures and stickers. While the microphone is held, the screen and its page stay as they
 * are, whatever else is opened.
 */
class VoiceScreen(page: SteamPage) :
    WebScreen(page, "${SteamPage.COMMUNITY}/chat/", page.activity.getString(R.string.steam_voice_title), voice = true) {
    private val handler = Handler(Looper.getMainLooper())
    private var talking = false
    private var silent = 0

    /** The friend to go to once the chat is up, and whether to call them. */
    private var wanted: Pair<Long, Boolean>? = null

    override val busy get() = talking

    fun friend(id: Long, call: Boolean) {
        wanted = id to call
        web?.takeIf { it.progress == 100 }?.let(::loaded)
    }

    override fun loaded(view: WebView) {
        val (id, call) = wanted ?: return
        if (view.url?.contains("/chat") != true) return
        wanted = null
        view.evaluateJavascript("${SteamWeb.asset(view.context, "ring.js")}(${id - FIRST_ACCOUNT}, $call)", null)
    }

    /** The microphone was given to the page. */
    fun heard() {
        silent = 0
        if (!talking) {
            talking = true
            Voice.left = ::leave
            Voice.start(page.activity.applicationContext)
            handler.postDelayed(::listen, EVERY)
        }
    }

    private fun listen() {
        if (!talking) return
        val shown = web ?: return over()
        shown.evaluateJavascript("!!(window.__dvTalking && window.__dvTalking())") { answer ->
            silent = if (answer == "true") 0 else silent + 1
            // A moment of quiet is the microphone being changed, not the talk ending.
            if (silent >= 4) over() else handler.postDelayed(::listen, EVERY)
        }
    }

    private fun leave() {
        destroy()
        page.voiceEnded()
    }

    private fun over() {
        if (!talking) return
        talking = false
        Voice.left = null
        Voice.stop(page.activity.applicationContext)
    }

    override fun destroy() {
        over()
        super.destroy()
    }

    private companion object {
        const val EVERY = 2000L

        /** What Steam adds to an account's number to make its identifier. */
        const val FIRST_ACCOUNT = 76561197960265728L
    }
}
