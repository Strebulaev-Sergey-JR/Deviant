package app.gamedeck.play

import android.app.Activity
import android.content.ActivityNotFoundException
import android.content.Intent
import android.net.Uri
import android.os.Bundle
import android.speech.RecognitionListener
import android.speech.RecognizerIntent
import android.speech.SpeechRecognizer
import android.util.Log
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
import app.gamedeck.cameraRoom
import app.gamedeck.Images
import app.gamedeck.Library
import app.gamedeck.R
import app.gamedeck.Rows
import app.gamedeck.ShellActivity
import app.gamedeck.SteamWeb
import app.gamedeck.px
import app.gamedeck.steam.ChatHost
import app.gamedeck.steam.Conversation
import app.gamedeck.steam.FriendList
import app.gamedeck.steam.FriendsHost
import app.gamedeck.steam.Panel
import app.gamedeck.steam.Peer
import app.gamedeck.steam.SteamPage
import app.gamedeck.steam.Talks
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
            val cut = insets.getInsets(WindowInsets.Type.displayCutout())
            val keyboard = insets.getInsets(WindowInsets.Type.ime()).bottom
            v.setPadding(cut.left, v.cameraRoom(cut.top), cut.right, keyboard)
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
            put(Panel(game, FrameLayout(game), false, { false }) {}.apply { empty(R.string.chat_empty, R.drawable.ic_people) }.view)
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
            if (listening == null) social.withMicrophone { listen() } else stopListening()
        }
        dictate.setCompoundDrawablesRelativeWithIntrinsicBounds(R.drawable.ic_mic, 0, 0, 0)
        for (words in game.resources.getStringArray(R.array.chat_quick)) {
            chip(words) { talk?.say(words) }
        }
    }

    /** Said over the line that is written in, for a few seconds: a word of the system's own would cover it. */
    private fun tell(words: Int) {
        val said: TextView = view.findViewById(R.id.panel_said)
        said.removeCallbacks(unsay)
        said.setText(words)
        // The line and the buttons by it are the last of the conversation's own.
        val talking = talk?.view as? ViewGroup
        val line = talking?.getChildAt(talking.childCount - 1)?.height ?: 0
        (said.layoutParams as FrameLayout.LayoutParams).bottomMargin = line + said.px(4)
        said.visibility = View.VISIBLE
        said.postDelayed(unsay, TOLD)
    }

    private val unsay = Runnable { view.findViewById<View>(R.id.panel_said).visibility = View.GONE }

    private fun speech() = Intent(RecognizerIntent.ACTION_RECOGNIZE_SPEECH)
        .putExtra(RecognizerIntent.EXTRA_LANGUAGE_MODEL, RecognizerIntent.LANGUAGE_MODEL_FREE_FORM)

    /**
     * The phone's own window for speaking, for where its recogniser will not serve us: the window has its
     * own leave to use the microphone and its own languages.
     */
    private fun askSystem() {
        try {
            social.dictate(speech()) { talk?.say(it) }
        } catch (e: ActivityNotFoundException) {
            tell(R.string.chat_no_speech)
        } catch (e: SecurityException) {
            // Some phones keep their window for speaking to themselves.
            Log.w("Deviant", "the window for speaking did not open", e)
            tell(R.string.chat_no_speech)
        }
    }

    /**
     * Writes down what is said, into the line, without leaving the game. A language the recogniser does
     * not have is left out on a second try, which takes the phone's own.
     */
    private fun listen(language: Boolean = true) {
        if (talk == null) return
        unsay.run()
        if (!SpeechRecognizer.isRecognitionAvailable(game)) {
            askSystem()
            return
        }
        stopListening()
        val recognizer = SpeechRecognizer.createSpeechRecognizer(game)
        recognizer.setRecognitionListener(object : RecognitionListener {
            override fun onResults(results: Bundle?) {
                results?.getStringArrayList(SpeechRecognizer.RESULTS_RECOGNITION)?.firstOrNull()?.let { talk?.say(it) }
                stopListening()
            }

            override fun onError(error: Int) {
                stopListening()
                // The number is what a report about it has to go by.
                Log.w("Deviant", "speech recognition failed with error $error")
                when (error) {
                    SpeechRecognizer.ERROR_NO_MATCH, SpeechRecognizer.ERROR_SPEECH_TIMEOUT -> tell(R.string.chat_heard_nothing)
                    SpeechRecognizer.ERROR_NETWORK, SpeechRecognizer.ERROR_NETWORK_TIMEOUT -> tell(R.string.error_network)
                    SpeechRecognizer.ERROR_LANGUAGE_NOT_SUPPORTED, SpeechRecognizer.ERROR_LANGUAGE_UNAVAILABLE ->
                        if (language) listen(language = false) else askSystem()
                    else -> askSystem()
                }
            }

            override fun onReadyForSpeech(params: Bundle?) {}
            override fun onBeginningOfSpeech() {}
            override fun onRmsChanged(rmsdB: Float) {}
            override fun onBufferReceived(buffer: ByteArray?) {}
            override fun onEndOfSpeech() {}
            override fun onPartialResults(partialResults: Bundle?) {}
            override fun onEvent(eventType: Int, params: Bundle?) {}
        })
        listening = recognizer
        dictate.setText(R.string.chat_listening)
        dictate.isSelected = true
        val asked = speech()
        if (language) asked.putExtra(RecognizerIntent.EXTRA_LANGUAGE, game.resources.configuration.locales[0].toLanguageTag())
        recognizer.startListening(asked)
    }

    fun stopListening() {
        listening?.destroy()
        listening = null
        dictate.setText(R.string.chat_voice_input)
        dictate.isSelected = false
    }

    private companion object {
        private var apartDone = false

        /** How long [tell] is in sight. */
        private const val TOLD = 4_000L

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
