package app.gamedeck.play

import android.app.Activity
import android.content.ActivityNotFoundException
import android.content.ComponentName
import android.content.Intent
import android.media.AudioFocusRequest
import android.media.AudioManager
import android.net.Uri
import android.os.Bundle
import android.speech.RecognitionListener
import android.speech.RecognitionService
import android.speech.RecognizerIntent
import android.speech.SpeechRecognizer
import android.util.Log
import android.view.Gravity
import android.view.View
import android.view.ViewGroup
import android.view.WindowInsets
import android.view.WindowManager
import android.view.inputmethod.InputMethodManager
import android.webkit.WebView
import android.widget.FrameLayout
import android.widget.ImageView
import android.widget.LinearLayout
import android.widget.ProgressBar
import android.widget.TextView
import app.gamedeck.Images
import app.gamedeck.Library
import app.gamedeck.R
import app.gamedeck.Rows
import app.gamedeck.ShellActivity
import app.gamedeck.SteamWeb
import app.gamedeck.cameraRoom
import app.gamedeck.px
import app.gamedeck.steam.ChatHost
import app.gamedeck.steam.Conversation
import app.gamedeck.steam.FriendList
import app.gamedeck.steam.FriendsHost
import app.gamedeck.steam.Panel
import app.gamedeck.steam.Peer
import app.gamedeck.steam.SteamPage
import app.gamedeck.steam.Talks
import app.gamedeck.steam.Voice
import app.gamedeck.steam.steamError
import java.io.File

/**
 * The side of the screen that has friends, conversations and the game's guides while the game goes on
 * beside it. [chat] is null where nobody is signed in. All it holds goes when it is closed.
 */
class GamePanel(
    private val game: GameActivity,
    private val root: FrameLayout,
    private val social: GameChat,
    private val chat: Talks?,
    private val steamId: String,
) {
    val view: View = game.layoutInflater.inflate(R.layout.game_panel, root, false)
    private val bar: View = view.findViewById(R.id.panel_bar)
    private val body: FrameLayout = view.findViewById(R.id.panel_body)
    private val quick: View = view.findViewById(R.id.panel_quick)
    private val images = Images(File(game.cacheDir, "art"))

    private var talk: Conversation? = null
    private var peer: Peer? = null
    private var name = ""

    /** A page of Steam that is on view: the guides, or what was linked to. */
    private var web: WebView? = null
    private var guides = false
    private var listening: SpeechRecognizer? = null

    /** The dictation that goes on; none while the system's window is the one that listens. */
    private var dictation: Dictation? = null

    /** What is held so that the microphone is free for dictating. */
    private var focus: AudioFocusRequest? = null
    private var heldTalk = false

    /** Above the line that is written in, once there is something to say. */
    private val said: TextView = view.findViewById(R.id.panel_said)

    /** A keyboard on a low screen leaves room only for what is written and what was said. */
    private var tight = false

    /** The same list of friends as in the app; none where nobody is signed in. */
    private val friends: FriendList? by lazy {
        chat?.let {
            FriendList(object : FriendsHost {
                override val activity: Activity get() = game
                override val images: Images get() = this@GamePanel.images
                override val voicePage = false
                override fun talk(peer: Peer, name: String) = showTalk(peer, name)
                override fun site(address: String, title: String) = page(address)
                override fun call(friend: Long, name: String) {
                    social.call(friend, name)
                }
                override fun settings(rows: Rows) {
                    rows.toggle(R.drawable.ic_window, R.string.chat_popups, on = { social.popups }) { social.popups = it }
                }
            }, it)
        }
    }

    init {
        val panel = view.findViewById<View>(R.id.panel)
        // Sideways the game stays in sight beside it.
        if (root.width > root.height) panel.layoutParams.width = minOf(root.px(420), root.width * 2 / 3)
        view.setOnClickListener { social.closePanel() }
        view.setOnGenericMotionListener { _, _ -> true }
        view.setOnApplyWindowInsetsListener { v, insets ->
            // The system's bars come over the game at a swipe without saying so: their room is left free.
            val cut = insets.getInsetsIgnoringVisibility(WindowInsets.Type.displayCutout() or WindowInsets.Type.systemBars())
            val keyboard = insets.getInsets(WindowInsets.Type.ime()).bottom
            v.setPadding(cut.left, v.cameraRoom(cut.top), cut.right, maxOf(keyboard, cut.bottom))
            tight = keyboard > 0 && root.height - keyboard < root.px(360)
            chrome()
            insets
        }
        // The window stays as large as it is, and the panel is told how high the keyboard stands.
        game.window.setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_ADJUST_RESIZE)
        view.findViewById<View>(R.id.panel_back).setOnClickListener { back() }
        view.findViewById<View>(R.id.panel_close).setOnClickListener { social.closePanel() }
        view.findViewById<View>(R.id.panel_call).setOnClickListener { peer?.let { social.call(it.id, name) } }
        view.findViewById<View>(R.id.panel_friends).setOnClickListener { showFriends() }
        view.findViewById<View>(R.id.panel_guides).apply {
            visibility = if (game.appId > 0) View.VISIBLE else View.GONE
            setOnClickListener { showGuides() }
        }
        chips()
        chat?.start()
    }

    /** The one row on top: what can be gone to, or else where one is. */
    private fun chrome() {
        val talking = talk != null && web == null
        val deeper = talk != null || web != null && !guides
        bar.visibility = if (tight) View.GONE else View.VISIBLE
        view.findViewById<View>(R.id.panel_back).visibility = if (deeper) View.VISIBLE else View.GONE
        view.findViewById<View>(R.id.panel_tabs).visibility = if (deeper) View.GONE else View.VISIBLE
        view.findViewById<View>(R.id.panel_heading).visibility = if (deeper) View.VISIBLE else View.GONE
        view.findViewById<TextView>(R.id.panel_title).text = if (talking) name else "Steam"
        // A group has no picture and no state of its own.
        val friend = if (talking && peer?.group == false) View.VISIBLE else View.GONE
        view.findViewById<View>(R.id.panel_face).visibility = friend
        view.findViewById<View>(R.id.talk_status).visibility = friend
        view.findViewById<View>(R.id.panel_call).visibility = if (talking && peer?.group == false) View.VISIBLE else View.GONE
        view.findViewById<View>(R.id.panel_friends).isSelected = !guides
        view.findViewById<View>(R.id.panel_guides).isSelected = guides
        quick.visibility = if (talking && !tight) View.VISIBLE else View.GONE
        talk?.compact(tight)
    }

    private fun put(shown: View) {
        body.removeAllViews()
        body.addView(shown, -1, -1)
        chrome()
    }

    private fun hideKeyboard() {
        game.getSystemService(InputMethodManager::class.java).hideSoftInputFromWindow(view.windowToken, 0)
    }

    fun showFriends() {
        leaveTalk()
        closeWeb()
        guides = false
        hideKeyboard()
        val list = friends
        if (list == null) {
            put(Panel(game, FrameLayout(game), false, { false }) {}.apply { empty(R.string.needs_sign_in, R.drawable.ic_people) }.view)
        } else {
            put(list.view)
            list.shown()
        }
        view.findViewById<View>(R.id.panel_friends).requestFocus()
    }

    fun showTalk(peer: Peer, name: String) {
        val chat = chat ?: return
        leaveTalk()
        closeWeb()
        guides = false
        this.peer = peer
        this.name = name
        val opened = Conversation(host, chat, peer, name)
        talk = opened
        opened.named = {
            this.name = opened.name
            chrome()
        }
        // Nothing of the friend who was talked with before.
        view.findViewById<TextView>(R.id.talk_status).text = null
        view.findViewById<ImageView>(R.id.talk_avatar).run {
            tag = null
            setImageDrawable(null)
        }
        opened.topRow = bar
        put(opened.view)
        opened.shown()
    }

    fun showGuides() {
        leaveTalk()
        closeWeb()
        guides = true
        hideKeyboard()
        page("${SteamPage.COMMUNITY}/app/${game.appId}/guides/")
    }

    fun showPage(address: String) {
        leaveTalk()
        closeWeb()
        guides = false
        hideKeyboard()
        page(address)
    }

    private fun leaveTalk() {
        stopListening()
        unsay.run()
        talk?.hidden()
        talk = null
        peer = null
    }

    /** The game is out of sight: what comes now has not been read. */
    fun hidden() {
        stopListening()
        chat?.reading = null
    }

    fun shown() {
        if (web == null) talk?.shown()
    }

    /** One of Steam's pages in the panel; the conversation it was linked from waits underneath. */
    private fun page(address: String) {
        closeWeb()
        apart()
        if (talk != null) chat?.reading = null
        val frame = FrameLayout(game)
        val busy = ProgressBar(game, null, android.R.attr.progressBarStyleHorizontal).apply { isIndeterminate = true }
        // After the engine has gone there is nothing to reload: the page is made anew.
        val panel = Panel(game, frame, false, { false }) { web?.reload() ?: page(address) }
        // The page that says it could not be fetched is not shown in the fetched one's place.
        var broken = false
        val shown = SteamWeb.create(
            game,
            onLoading = { _, loading ->
                if (loading) broken = false
                busy.visibility = if (loading) View.VISIBLE else View.GONE
                if (!loading) panel.done()
            },
            onGone = {
                closeWeb()
                panel.reset()
                panel.failed(R.string.error_steam)
            },
            onShown = { if (!broken) panel.ready() },
            onError = { _, _ ->
                broken = true
                panel.reset()
                panel.failed(R.string.error_network)
            },
        )
        web = shown
        frame.addView(shown, -1, -1)
        frame.addView(busy, FrameLayout.LayoutParams(-1, frame.px(4)))
        put(panel.view)
        shown.loadUrl(address)
    }

    private fun closeWeb() {
        web?.let {
            (it.parent as? ViewGroup)?.removeView(it)
            it.destroy()
        }
        web = null
    }

    /** Out of what is open, one step, and at the end out of the panel. */
    fun back() {
        val shown = web
        val open = talk
        when {
            shown?.canGoBack() == true -> shown.goBack()
            shown != null && open != null -> {
                closeWeb()
                put(open.view)
                open.shown()
            }
            shown != null && !guides -> showFriends()
            open != null -> showFriends()
            else -> social.closePanel()
        }
    }

    fun changed() {
        talk?.changed()
        if (talk == null && !guides) friends?.changed()
    }

    private val host = object : ChatHost {
        override val activity: Activity get() = game
        override val images: Images get() = this@GamePanel.images
        override fun open(address: String) = page(address)
        override fun product(appId: Int) = page("${SteamPage.STORE}/app/$appId/")
        override fun pickPhoto(done: (Uri) -> Unit) = social.pickPhoto(done)
        override fun gameName(appId: Int) = Library.cached(game, steamId).firstOrNull { it.appId == appId }?.name

        /** The app's side asks before it quits one game to join another. */
        override fun join(appId: Int, connect: String) {
            game.startActivity(ShellActivity.joining(game, appId, connect))
        }

        override fun games() = Library.cached(game, steamId)
            .sortedByDescending { it.lastPlayed }.map { it.appId to it.name }

        override fun gamePicture(view: ImageView, appId: Int) {
            Library.cached(game, steamId).firstOrNull { it.appId == appId }?.let { images.round(view, it) }
        }

        override fun describe(error: Throwable) = steamError(error)
    }

    private lateinit var dictate: TextView

    private fun chips() {
        val row: LinearLayout = view.findViewById(R.id.panel_quick_row)
        fun chip(words: String, done: () -> Unit) = TextView(game, null, 0, R.style.Chip).also {
            it.text = words
            it.setOnClickListener { done() }
            row.addView(it, LinearLayout.LayoutParams(-2, row.px(36)).apply { marginEnd = row.px(8) })
        }
        dictate = chip(game.getString(R.string.chat_voice_input)) {
            if (dictation == null) social.withMicrophone(::refused) { startDictation() } else stopListening()
        }
        dictate.setCompoundDrawablesRelativeWithIntrinsicBounds(R.drawable.ic_mic, 0, 0, 0)
        for (words in game.resources.getStringArray(R.array.chat_quick)) {
            chip(words) { talk?.say(words) }
        }
    }

    /** Said above the line that is written in, for a few seconds, in a row of its own: nothing is covered. */
    private fun tell(words: Int) {
        val talking = talk?.view as? ViewGroup ?: return
        said.removeCallbacks(unsay)
        said.setText(words)
        (said.parent as? ViewGroup)?.removeView(said)
        val place = LinearLayout.LayoutParams(-2, -2).apply {
            gravity = Gravity.CENTER_HORIZONTAL
            setMargins(said.px(12), 0, said.px(12), said.px(4))
        }
        // The line and the buttons by it are the last of the conversation's own.
        talking.addView(said, talking.childCount - 1, place)
        said.visibility = View.VISIBLE
        said.postDelayed(unsay, TOLD)
    }

    private val unsay = Runnable { said.visibility = View.GONE }

    private fun speech() = Intent(RecognizerIntent.ACTION_RECOGNIZE_SPEECH)
        .putExtra(RecognizerIntent.EXTRA_LANGUAGE_MODEL, RecognizerIntent.LANGUAGE_MODEL_FREE_FORM)

    private fun language() = game.resources.configuration.locales[0].toLanguageTag()

    /** Why it did not work; with no cause there was nobody to ask. */
    private fun why(cause: Dictation.Cause?) = when (cause) {
        null -> R.string.chat_no_recognizer
        Dictation.Cause.HEARD_NOTHING -> R.string.chat_heard_nothing
        Dictation.Cause.NETWORK -> R.string.error_network
        Dictation.Cause.BUSY -> R.string.chat_microphone_busy
        Dictation.Cause.DENIED -> R.string.chat_recognizer_denied
        Dictation.Cause.LANGUAGE -> R.string.chat_no_language
        Dictation.Cause.OTHER -> R.string.chat_no_speech
    }

    /** Keeps what went wrong for a report; a dictation that just worked says nothing. */
    private fun keep(asked: Dictation, end: String) {
        if (asked.troubled) Report.speech(game, asked.told(end))
    }

    private fun refused() {
        val asked = Dictation(emptyList())
        asked.note("Deviant was not allowed to use the microphone")
        keep(asked, "nothing was tried")
        tell(R.string.steam_no_microphone)
    }

    /** Writes down what is said, into the line, without leaving the game. */
    private fun startDictation() {
        if (talk == null) return
        stopListening()
        unsay.run()
        val installed = game.packageManager.queryIntentServices(Intent(RecognitionService.SERVICE_INTERFACE), 0)
            .map { ComponentName(it.serviceInfo.packageName, it.serviceInfo.name).flattenToShortString() }
        val asked = Dictation(installed)
        takeMicrophone()
        if (installed.isEmpty() && !SpeechRecognizer.isRecognitionAvailable(game)) {
            asked.note("no recogniser is installed")
            askSystem(asked)
            return
        }
        dictation = asked
        dictate.setText(R.string.chat_listening)
        dictate.isSelected = true
        listen(asked)
    }

    private val again = Runnable { dictation?.let(::listen) }

    private fun listen(asked: Dictation) {
        val now = asked.now
        val named = now.recognizer?.let(ComponentName::unflattenFromString)
        val recognizer = if (named == null) {
            SpeechRecognizer.createSpeechRecognizer(game)
        } else {
            SpeechRecognizer.createSpeechRecognizer(game, named)
        }
        recognizer.setRecognitionListener(object : RecognitionListener {
            override fun onResults(results: Bundle?) {
                val words = results?.getStringArrayList(SpeechRecognizer.RESULTS_RECOGNITION)?.firstOrNull()
                words?.let { talk?.say(it) }
                keep(asked, if (words == null) "no words came" else "written by ${now.recognizer ?: "the phone's recogniser"}")
                release()
                freeMicrophone()
            }

            override fun onError(error: Int) = failed(asked, error)

            override fun onReadyForSpeech(params: Bundle?) {}
            override fun onBeginningOfSpeech() {}
            override fun onRmsChanged(rmsdB: Float) {}
            override fun onBufferReceived(buffer: ByteArray?) {}
            override fun onEndOfSpeech() {}
            override fun onPartialResults(partialResults: Bundle?) {}
            override fun onEvent(eventType: Int, params: Bundle?) {}
        })
        listening = recognizer
        val intent = speech()
        if (now.language) intent.putExtra(RecognizerIntent.EXTRA_LANGUAGE, language())
        try {
            recognizer.startListening(intent)
        } catch (e: SecurityException) {
            Log.w("Deviant", "a recogniser did not let itself be asked", e)
            failed(asked, SpeechRecognizer.ERROR_CLIENT)
        }
    }

    private fun failed(asked: Dictation, error: Int) {
        Log.w("Deviant", "speech recognition failed with error $error")
        listening?.destroy()
        listening = null
        when {
            // A moment for the one that gave up to let go of the microphone.
            asked.failed(error, language()) -> view.postDelayed(again, NEXT)
            asked.cause == Dictation.Cause.HEARD_NOTHING || asked.cause == Dictation.Cause.NETWORK -> {
                keep(asked, "given up")
                release()
                freeMicrophone()
                tell(why(asked.cause))
            }
            else -> askSystem(asked)
        }
    }

    /**
     * The phone's own window for speaking, for where no recogniser will serve us: the window has its
     * own leave to use the microphone and its own languages.
     */
    private fun askSystem(asked: Dictation) {
        release()
        fun over(end: String, words: Int?) {
            keep(asked, end)
            freeMicrophone()
            words?.let(::tell)
        }
        try {
            social.dictate(speech()) { result, words ->
                if (words != null) {
                    talk?.say(words)
                    over("written by the system's window", null)
                } else {
                    over("the system's window gave nothing, result $result", why(asked.cause))
                }
            }
        } catch (e: ActivityNotFoundException) {
            over("there is no window for speaking", why(asked.cause))
        } catch (e: SecurityException) {
            // Some phones keep their window for speaking to themselves.
            Log.w("Deviant", "the window for speaking did not open", e)
            over("the window for speaking did not open", why(asked.cause))
        }
    }

    /** Has other sound stand by, and a talk by voice not listen, so that the recogniser gets the microphone. */
    private fun takeMicrophone() {
        freeMicrophone()
        val request = AudioFocusRequest.Builder(AudioManager.AUDIOFOCUS_GAIN_TRANSIENT_EXCLUSIVE).build()
        game.getSystemService(AudioManager::class.java).requestAudioFocus(request)
        focus = request
        if (Voice.current(game) != null) {
            Voice.holdMicrophone(game)
            heldTalk = true
        }
    }

    private fun freeMicrophone() {
        focus?.let { game.getSystemService(AudioManager::class.java).abandonAudioFocusRequest(it) }
        focus = null
        if (heldTalk && Voice.current(game) != null) Voice.letMicrophoneGo(game)
        heldTalk = false
    }

    /** Lets go of the recogniser and shows that nothing listens. */
    private fun release() {
        view.removeCallbacks(again)
        listening?.destroy()
        listening = null
        dictation = null
        dictate.setText(R.string.chat_voice_input)
        dictate.isSelected = false
    }

    fun stopListening() {
        val asked = dictation ?: return
        keep(asked, "stopped")
        release()
        freeMicrophone()
    }

    private companion object {
        private var apartDone = false

        /** How long [tell] is in sight. */
        private const val TOLD = 4_000L

        /** Before the next recogniser is asked. */
        private const val NEXT = 200L

        /**
         * Android lets only one process of an app keep a web engine's files in the usual place, and
         * the app's own may be open: the game's process keeps its own. Said before the first page.
         */
        fun apart() {
            if (apartDone) return
            apartDone = true
            runCatching { WebView.setDataDirectorySuffix("game") }
        }
    }

    fun close() {
        friends?.hidden()
        leaveTalk()
        closeWeb()
        hideKeyboard()
        game.window.setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_ADJUST_NOTHING)
        chat?.close()
        images.close()
    }
}
