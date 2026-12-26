package app.gamedeck

import android.app.Activity
import android.app.AlertDialog
import android.content.ComponentCallbacks2
import android.content.Context
import android.content.Intent
import android.content.res.Configuration
import android.net.ConnectivityManager
import android.os.Looper
import android.os.Handler
import android.os.Build
import android.os.Bundle
import android.view.KeyEvent
import android.view.View
import android.widget.LinearLayout
import android.widget.TextView
import android.window.OnBackInvokedDispatcher
import app.gamedeck.play.AntiCheat
import app.gamedeck.play.GameActivity
import app.gamedeck.play.LaunchOptions
import app.gamedeck.play.Report
import app.gamedeck.steam.Chat
import app.gamedeck.steam.ChatAlerts
import app.gamedeck.steam.ChatWatch
import app.gamedeck.steam.SteamPage
import java.io.File
import java.util.concurrent.Executors

/** The signed-in app: a side rail, the library, Steam and the settings. */
class ShellActivity : Activity() {
    private val tabs = listOf(R.id.tab_library, R.id.tab_steam, R.id.tab_settings)
    private val worker = Executors.newFixedThreadPool(3)
    private lateinit var session: Session
    private lateinit var images: Images
    private lateinit var library: LibraryPage
    private lateinit var page: GamePage
    private lateinit var settings: SettingsPage
    private lateinit var steam: SteamPage
    private var tab = R.id.tab_library
    private var opened: Game? = null
    private var optionsOpen = false
    private val asks = WebAsks(this) { steam.heard() }

    override fun attachBaseContext(base: Context) = super.attachBaseContext(Language.wrap(base))

    /** How the screen was before, until it is that way again. */
    private var before: Bundle? = null

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        Look.apply(this)
        images = Images(File(cacheDir, "art"))
        before = savedInstanceState
        // The sign-in and the games are read while the screen is being put together.
        worker.execute {
            val saved = SignIn.session ?: SessionStore(this).load()
            val games = saved?.let { Library.cached(this, it.steamId) }.orEmpty()
            runOnUiThread {
                when {
                    isFinishing || isDestroyed -> Unit
                    saved == null -> leave()
                    else -> begin(saved, games)
                }
            }
        }
        setContentView(R.layout.activity_shell)
        view<View>(R.id.shell_root).visibility = View.INVISIBLE
    }

    private fun begin(saved: Session, games: List<Game>) {
        SignIn.adopt(saved)
        session = saved
        library = LibraryPage(this, images, ::openGame, ::play, ::refresh)
        page = GamePage(this, images, worker, ::play, ::openOptions, ::browse)
        settings = SettingsPage(this, session, images, worker, ::openSteam, ::browse, ::signOut)
        steam = SteamPage(
            this, session, images, worker,
            owned = { appId -> Library.owned(this, session.steamId, appId) },
            openGame = ::openGame,
            leave = ::select,
            asks = asks,
            joinGame = ::join,
        )
        arrange(resources.configuration)

        tabs.forEach { id ->
            view<View>(id).setOnClickListener {
                // Tapping the open tab again goes back to where it starts.
                if (id == tab && id == R.id.tab_library) {
                    opened = null
                    optionsOpen = false
                }
                if (id == tab && id == R.id.tab_steam) steam.again() else select(id)
            }
        }
        view<View>(R.id.game_back).setOnClickListener { closeGame() }
        view<View>(R.id.options_back).setOnClickListener { closeOptions() }
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
            onBackInvokedDispatcher.registerOnBackInvokedCallback(OnBackInvokedDispatcher.PRIORITY_DEFAULT) { back() }
        }

        library.show(games, loading = true)
        // The screen starts anew when the language changes, and after a game has had all the memory.
        val open = before?.getInt(OPENED) ?: 0
        games.firstOrNull { it.appId == open }?.let(::openGame)
        select(before?.getInt(TAB)?.takeIf { it in tabs } ?: R.id.tab_library)
        before = null
        openChat()
        view<View>(R.id.shell_root).visibility = View.VISIBLE
        refresh()
        SignIn.renewIfDue(this)
        getReady()
        if (started) follow()
    }

    /** An update of the app may bring another runtime. It is fetched now and not when a game is to start. */
    private fun getReady() {
        val app = applicationContext
        worker.execute {
            if (Games.onPhone(app).complete.isEmpty() || Ready.done(app)) return@execute
            if (getSystemService(ConnectivityManager::class.java).isActiveNetworkMetered) return@execute
            runOnUiThread { if (started) DownloadService.getReady(this) }
        }
    }

    override fun onNewIntent(intent: Intent) {
        super.onNewIntent(intent)
        setIntent(intent)
        if (::session.isInitialized) openChat()
    }

    /** A message's notification was pressed. */
    private fun openChat() {
        val friend = intent.getLongExtra(EXTRA_CHAT, 0)
        if (friend == 0L) return
        intent.removeExtra(EXTRA_CHAT)
        select(R.id.tab_steam)
        steam.openChat(friend)
    }

    override fun onConfigurationChanged(newConfig: Configuration) {
        super.onConfigurationChanged(newConfig)
        if (::session.isInitialized) arrange(newConfig)
    }

    override fun onSaveInstanceState(outState: Bundle) {
        super.onSaveInstanceState(outState)
        before?.let { return outState.putAll(it) }
        outState.putInt(TAB, tab)
        outState.putInt(OPENED, opened?.appId ?: 0)
    }

    private fun arrange(config: Configuration) {
        arrangeShell(
            view(R.id.shell_root), view<LinearLayout>(R.id.rail), view(R.id.content),
            view(R.id.header), view(R.id.search_row), view(R.id.search), config.isPortrait,
        )
        arrangeGame(view(R.id.game_columns), view(R.id.game_about), view(R.id.game_actions), config.isPortrait)
        steam.arrange()
    }

    /** Android lets an app begin such work only while it is looked at. */
    private var started = false

    override fun onStart() {
        super.onStart()
        started = true
        watchTest()
        if (::session.isInitialized) follow()
    }

    /** The last part of the launch test goes on only as long as somebody looks at it. */
    private fun watchTest() {
        WindowsTest.watched = started && tab == R.id.tab_settings
    }

    /** Keeps what is on view up to date, for as long as it is. */
    private fun follow() {
        steam.resume()
        Updater.bind(this, view(R.id.update))
        Downloads.listener = ::showDownload
        showDownload()
        WindowsTest.listener = settings::showWindowsTest
        settings.showWindowsTest()
    }

    override fun onResume() {
        super.onResume()
        // The game's process may still be on its way out when this screen comes back.
        window.decorView.postDelayed(::reportEndedGame, 1000)
        window.decorView.postDelayed(::resumeDownload, 1000)
    }

    /** A download that made way for a game goes on once no game is left. */
    private fun resumeDownload() {
        val (appId, name) = heldDownload ?: return
        if (isFinishing || isDestroyed || GameActivity.running(this)) return
        heldDownload = null
        DownloadService.start(this, appId, name)
    }

    /** A game whose desktop closes takes its process with it, so it is here that this gets said. */
    private fun reportEndedGame() {
        val lastRun = GameActivity.lastRun(this)
        if (isFinishing || isDestroyed || !lastRun.isFile || GameActivity.running(this)) return
        val name = lastRun.readText()
        lastRun.delete()
        AlertDialog.Builder(this)
            .setMessage(getString(R.string.closed_early, name))
            .setPositiveButton(R.string.copy_report) { _, _ -> Report.copy(this, name) }
            .setNegativeButton(R.string.close, null)
            .showFullscreen()
    }

    override fun onDestroy() {
        worker.shutdownNow()
        if (::steam.isInitialized) steam.drop(everything = true)
        images.close()
        super.onDestroy()
    }

    override fun onTrimMemory(level: Int) {
        super.onTrimMemory(level)
        if (level < ComponentCallbacks2.TRIM_MEMORY_BACKGROUND) return
        images.trim()
        if (::steam.isInitialized) steam.trim()
    }

    override fun onStop() {
        started = false
        watchTest()
        Updater.unbind(view(R.id.update))
        Downloads.listener = null
        WindowsTest.listener = null
        if (::steam.isInitialized) steam.pause()
        super.onStop()
        // A moment later it is clear whether the player left or only went on to another screen of ours.
        val app = applicationContext
        // Not during a talk: changing the icon may take the app's screens with it.
        if (!::steam.isInitialized || !steam.talking) Handler(Looper.getMainLooper()).postDelayed({ LauncherIcon.followWhenAway(app) }, 1000)
    }

    override fun onWindowFocusChanged(hasFocus: Boolean) {
        super.onWindowFocusChanged(hasFocus)
        if (hasFocus) goFullscreen()
    }

    @Deprecated("Only called below Android 13")
    override fun onBackPressed() = back()

    /** Shoulder buttons of a gamepad move between tabs. */
    override fun onKeyDown(keyCode: Int, event: KeyEvent): Boolean {
        if (!::session.isInitialized) return super.onKeyDown(keyCode, event)
        val step = when (keyCode) {
            KeyEvent.KEYCODE_BUTTON_L1 -> -1
            KeyEvent.KEYCODE_BUTTON_R1 -> 1
            else -> return super.onKeyDown(keyCode, event)
        }
        select(tabs[(tabs.indexOf(tab) + step + tabs.size) % tabs.size])
        return true
    }

    private fun back() {
        when {
            !::session.isInitialized -> finish()
            tab == R.id.tab_steam && steam.back() -> Unit
            optionsOpen && tab == R.id.tab_library -> closeOptions()
            opened != null && tab == R.id.tab_library -> closeGame()
            tab != R.id.tab_library -> select(R.id.tab_library)
            // Leaving in the middle of a talk puts the app aside, so that the talk goes on.
            steam.talking -> moveTaskToBack(true)
            else -> finish()
        }
    }

    override fun onActivityResult(requestCode: Int, resultCode: Int, data: Intent?) = asks.chosen(requestCode, resultCode, data)

    override fun onRequestPermissionsResult(requestCode: Int, permissions: Array<String>, grantResults: IntArray) {
        if (requestCode == ChatWatch.ASKED) ChatWatch.start(this) else asks.permitted(requestCode, grantResults)
    }

    private fun select(id: Int) {
        mark(id)
        visible(R.id.library_page, id == R.id.tab_library && opened == null)
        visible(R.id.game_page, id == R.id.tab_library && opened != null && !optionsOpen)
        visible(R.id.options_page, id == R.id.tab_library && optionsOpen)
        visible(R.id.settings_page, id == R.id.tab_settings)
        if (id == R.id.tab_settings) settings.refresh()
        if (id == R.id.tab_library && opened == null) library.reread()
        if (id == R.id.tab_steam) steam.show() else steam.hide()
    }

    private fun mark(id: Int) {
        tab = id
        watchTest()
        tabs.forEach { view<View>(it).isSelected = it == id }
    }

    private fun refresh() {
        // With a saved list on screen the update happens quietly.
        library.show(null, loading = true)
        val app = applicationContext
        worker.execute {
            val result = runCatching { Library.fetch(app, session) }
            runOnUiThread {
                if (isDestroyed) return@runOnUiThread
                result.onSuccess { library.show(it, loading = false) }
                    .onFailure { library.show(null, loading = false, problem = describe(it)) }
            }
        }
    }

    private fun openGame(game: Game) {
        opened = game
        page.show(game)
        select(R.id.tab_library)
    }

    private fun showDownload() {
        library.downloadsChanged()
        if (opened != null) page.refresh()
    }

    private fun openOptions(game: Game) {
        view<TextView>(R.id.options_game).text = game.name
        LaunchOptions(this, view(R.id.options_rows), game.appId)
        view<View>(R.id.options_scroll).scrollTo(0, 0)
        optionsOpen = true
        select(R.id.tab_library)
    }

    private fun closeOptions() {
        optionsOpen = false
        select(R.id.tab_library)
    }

    private fun openSteam() {
        if (!Phone.canPlay) return toast(Phone.verdict)
        makeRoom()
        GameActivity.openSteam(this)
    }

    /** Kept on disk: the library's process is closed while a game runs. */
    private var heldDownload: Pair<Int, String>?
        get() {
            val held = getSharedPreferences("held", MODE_PRIVATE)
            return held.getString("name", null)?.let { held.getInt("app", 0) to it }
        }
        set(value) {
            val edit = getSharedPreferences("held", MODE_PRIVATE).edit().clear()
            value?.let { edit.putInt("app", it.first).putString("name", it.second) }
            edit.apply()
        }

    /** A game gets all the memory, the processor and the network. */
    private fun makeRoom() {
        steam.drop()
        images.trim()
        Downloads.current?.takeIf { it.running }?.let {
            heldDownload = it.appId to it.name
            DownloadService.pause(this)
        }
    }

    private fun play(game: Game) = launch(game, "")

    private fun join(game: Game, connect: String) {
        // One that already runs would only come back to the front, without what takes it to the friend.
        if (GameActivity.running(this)) return toast(R.string.chat_game_running)
        launch(game, connect)
    }

    private fun launch(game: Game, join: String) {
        if (!Phone.canPlay) return toast(Phone.verdict)
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
            requestPermissions(arrayOf(android.Manifest.permission.POST_NOTIFICATIONS), 0)
        }
        // Looks through the game's folders, which takes a moment for a large one.
        Thread {
            val guard = AntiCheat.found(applicationContext, game.appId)
            runOnUiThread {
                when {
                    isFinishing || isDestroyed -> Unit
                    guard == null -> start(game, join)
                    else -> ask(getString(R.string.anti_cheat_warning, game.name, guard), R.string.play_anyway, guard) { start(game, join) }
                }
            }
        }.start()
    }

    private fun start(game: Game, join: String) {
        makeRoom()
        GameActivity.play(this, game, join)
    }

    private fun closeGame() {
        opened = null
        select(R.id.tab_library)
    }

    private fun browse(address: String) {
        val from = tab
        mark(R.id.tab_steam)
        visible(R.id.game_page, false)
        visible(R.id.options_page, false)
        visible(R.id.settings_page, false)
        steam.open(address, from)
    }

    private fun signOut() {
        DownloadService.pause(this)
        Downloads.publish(null)
        ChatWatch.stop(this)
        ChatAlerts.clearAll(this)
        steam.drop(everything = true)
        Chat.forget()
        SteamWeb.clear()
        WebSession.clear(this)
        Library.clear(this)
        Profile.clear(this)
        images.close()
        File(cacheDir, "art").deleteRecursively()
        SignIn.signOut(this) { leave() }
    }

    private fun leave() {
        startActivity(Intent(this, SignInActivity::class.java))
        finish()
    }

    private fun describe(error: Throwable): Int = steam.describe(error)

    private fun visible(id: Int, on: Boolean) {
        view<View>(id).visibility = if (on) View.VISIBLE else View.GONE
    }

    private fun <T : View> view(id: Int): T = findViewById(id)

    companion object {
        /** The friend whose conversation to open. */
        const val EXTRA_CHAT = "chat"
        private const val TAB = "tab"
        private const val OPENED = "opened"
    }
}
