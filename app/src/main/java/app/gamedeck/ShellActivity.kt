package app.gamedeck

import android.app.Activity
import android.app.AlertDialog
import android.content.ComponentCallbacks2
import android.content.Context
import android.content.Intent
import android.content.res.Configuration
import android.os.Looper
import android.os.Handler
import android.os.Build
import android.os.Bundle
import android.view.KeyEvent
import android.view.View
import android.webkit.WebView
import android.widget.FrameLayout
import android.widget.LinearLayout
import android.widget.TextView
import android.window.OnBackInvokedDispatcher
import app.gamedeck.play.AntiCheat
import app.gamedeck.play.GameActivity
import app.gamedeck.play.LaunchOptions
import app.gamedeck.play.Report
import java.io.File
import java.net.ConnectException
import java.net.SocketTimeoutException
import java.net.UnknownHostException
import java.util.concurrent.Executors

/** The signed-in app: a side rail, the native library, and Steam's pages for everything else. */
class ShellActivity : Activity() {
    private val tabs = listOf(R.id.tab_library, R.id.tab_steam, R.id.tab_settings)
    private val worker = Executors.newFixedThreadPool(3)
    private lateinit var session: Session
    private lateinit var images: Images
    private lateinit var library: LibraryPage
    private lateinit var page: GamePage
    private lateinit var settings: SettingsPage
    /** One page per tab, kept so that switching back is instant. [web] is the one on screen. */
    private val pages = mutableMapOf<Int, WebView>()
    private val loading = mutableSetOf<WebView>()
    private var web: WebView? = null
    private var tab = R.id.tab_library
    private var opened: Game? = null
    private var optionsOpen = false

    override fun attachBaseContext(base: Context) = super.attachBaseContext(Language.wrap(base))

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        Look.apply(this)
        val saved = SignIn.session ?: SessionStore(this).load()
        if (saved == null) {
            leave()
            return
        }
        session = saved
        images = Images(File(cacheDir, "art"))
        setContentView(R.layout.activity_shell)
        library = LibraryPage(this, images, ::openGame, ::play, ::refresh)
        page = GamePage(this, images, worker, ::play, ::openOptions, ::browse)
        settings = SettingsPage(this, session, images, worker, ::openSteam, ::browse, ::signOut)
        arrange(resources.configuration)

        tabs.forEach { id ->
            view<View>(id).setOnClickListener {
                // Tapping the open tab again goes back to where it starts.
                if (id == tab && id == R.id.tab_library) {
                    opened = null
                    optionsOpen = false
                }
                select(id)
            }
        }
        view<View>(R.id.game_back).setOnClickListener { closeGame() }
        view<View>(R.id.options_back).setOnClickListener { closeOptions() }
        view<View>(R.id.web_retry).setOnClickListener { openWeb(R.id.tab_steam, "$STORE/") }
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
            onBackInvokedDispatcher.registerOnBackInvokedCallback(OnBackInvokedDispatcher.PRIORITY_DEFAULT) { back() }
        }

        val games = Library.cached(this, session.steamId)
        library.show(games, loading = true)
        // The screen starts anew when the language changes, and after a game has had all the memory.
        val before = savedInstanceState?.getInt(OPENED) ?: 0
        games.firstOrNull { it.appId == before }?.let(::openGame)
        select(savedInstanceState?.getInt(TAB)?.takeIf { it in tabs } ?: R.id.tab_library)
        refresh()
        SignIn.renewIfDue(this)
        // The store is the slowest page, so it starts loading before it is asked for. It takes more memory
        // than all the rest of the app, which a phone with little of it has a better use for.
        if (!Memory.little(this)) {
            view<View>(R.id.web_frame).postDelayed({ if (!isDestroyed && !GameActivity.running(this)) prepare(R.id.tab_steam, "$STORE/") }, 1500)
        }
    }

    override fun onConfigurationChanged(newConfig: Configuration) {
        super.onConfigurationChanged(newConfig)
        if (::session.isInitialized) arrange(newConfig)
    }

    override fun onSaveInstanceState(outState: Bundle) {
        super.onSaveInstanceState(outState)
        outState.putInt(TAB, tab)
        outState.putInt(OPENED, opened?.appId ?: 0)
    }

    private fun arrange(config: Configuration) {
        arrangeShell(
            view(R.id.shell_root), view<LinearLayout>(R.id.rail), view(R.id.content),
            view(R.id.header), view(R.id.search_row), view(R.id.search), config.isPortrait,
        )
        arrangeGame(view(R.id.game_columns), view(R.id.game_about), view(R.id.game_actions), config.isPortrait)
    }

    override fun onStart() {
        super.onStart()
        if (!::session.isInitialized) return
        web?.onResume()
        Updater.bind(this, view(R.id.update))
        Downloads.listener = ::showDownload
        showDownload()
        WindowsTest.listener = settings::showWindowsTest
        settings.showWindowsTest()
    }

    override fun onResume() {
        super.onResume()
        // The game's process may still be on its way out when this screen comes back.
        if (::session.isInitialized) window.decorView.postDelayed(::reportEndedGame, 1000)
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
        dropPages(keep = null)
        if (::images.isInitialized) images.close()
        super.onDestroy()
    }

    override fun onTrimMemory(level: Int) {
        super.onTrimMemory(level)
        if (level >= ComponentCallbacks2.TRIM_MEMORY_BACKGROUND && ::images.isInitialized) {
            images.trim()
            dropPages(keep = web)
        }
    }

    override fun onStop() {
        Updater.unbind(view(R.id.update))
        Downloads.listener = null
        WindowsTest.listener = null
        pages.values.forEach { it.onPause() }
        super.onStop()
        // A moment later it is clear whether the player left or only went on to another screen of ours.
        val app = applicationContext
        Handler(Looper.getMainLooper()).postDelayed({ LauncherIcon.followWhenAway(app) }, 1000)
    }

    override fun onWindowFocusChanged(hasFocus: Boolean) {
        super.onWindowFocusChanged(hasFocus)
        if (hasFocus) goFullscreen()
    }

    @Deprecated("Only called below Android 13")
    override fun onBackPressed() = back()

    /** Shoulder buttons of a gamepad move between tabs. */
    override fun onKeyDown(keyCode: Int, event: KeyEvent): Boolean {
        val step = when (keyCode) {
            KeyEvent.KEYCODE_BUTTON_L1 -> -1
            KeyEvent.KEYCODE_BUTTON_R1 -> 1
            else -> return super.onKeyDown(keyCode, event)
        }
        select(tabs[(tabs.indexOf(tab) + step + tabs.size) % tabs.size])
        return true
    }

    private fun back() {
        val shown = web
        when {
            shown != null && shown.canGoBack() -> shown.goBack()
            optionsOpen && tab == R.id.tab_library -> closeOptions()
            opened != null && tab == R.id.tab_library -> closeGame()
            tab != R.id.tab_library -> select(R.id.tab_library)
            else -> finish()
        }
    }

    private fun select(id: Int) {
        val again = tab == id
        mark(id)
        visible(R.id.library_page, id == R.id.tab_library && opened == null)
        visible(R.id.game_page, id == R.id.tab_library && opened != null && !optionsOpen)
        visible(R.id.options_page, id == R.id.tab_library && optionsOpen)
        visible(R.id.settings_page, id == R.id.tab_settings)
        if (id == R.id.tab_settings) settings.refresh()
        if (id == R.id.tab_library && opened == null) library.reread()
        val web = pages[R.id.tab_steam]
        when {
            id != R.id.tab_steam -> hideWeb()
            again || web == null -> openWeb(id, "$STORE/")
            else -> showPage(web)
        }
    }

    private fun mark(id: Int) {
        tab = id
        tabs.forEach { view<View>(it).isSelected = it == id }
    }

    private fun webPage(key: Int): WebView = pages[key] ?: SteamWeb.create(
        this,
        onLoading = { view, busy ->
            if (busy) loading += view else loading -= view
            if (view === web) visible(R.id.web_progress, busy)
        },
        onGone = { view -> forget(view) },
    ).also {
        pages[key] = it
        it.visibility = View.GONE
        view<FrameLayout>(R.id.web_frame).addView(it, FrameLayout.LayoutParams(-1, -1))
    }

    private fun showPage(page: WebView) {
        web = page
        visible(R.id.web_page, true)
        visible(R.id.web_failed, false)
        visible(R.id.web_progress, page in loading)
        pages.values.forEach {
            it.visibility = if (it === page) View.VISIBLE else View.GONE
            if (it === page) it.onResume() else it.onPause()
        }
    }

    private fun hideWeb() {
        visible(R.id.web_page, false)
        web?.onPause()
        web = null
    }

    private fun openWeb(key: Int, address: String) {
        val page = webPage(key)
        loading += page
        showPage(page)
        load(page, address)
    }

    private fun prepare(key: Int, address: String) {
        if (pages[key] == null) load(webPage(key), address)
    }

    private fun load(page: WebView, address: String) {
        page.stopLoading()
        worker.execute {
            val result = runCatching { WebSession.get(session) }
            runOnUiThread {
                if (page !in pages.values) return@runOnUiThread
                result.onSuccess {
                    SteamWeb.applyCookies(it)
                    page.loadUrl(address)
                }.onFailure {
                    loading -= page
                    if (page === web) {
                        visible(R.id.web_progress, false)
                        visible(R.id.web_failed, true)
                        view<TextView>(R.id.web_error).setText(describe(it))
                    }
                    forget(page)
                }
            }
        }
    }

    private fun forget(page: WebView) {
        pages.values.remove(page)
        loading -= page
        if (web === page) web = null
        view<FrameLayout>(R.id.web_frame).removeView(page)
        page.destroy()
    }

    /** Web pages cost far more memory than the rest of the app, so they go when Android needs it. */
    private fun dropPages(keep: WebView?) {
        pages.values.filter { it !== keep }.forEach(::forget)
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
        dropPages(keep = null)
        images.trim()
        Downloads.current?.takeIf { it.running }?.let {
            heldDownload = it.appId to it.name
            DownloadService.pause(this)
        }
    }

    private fun play(game: Game) {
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
                    guard == null -> start(game)
                    else -> ask(getString(R.string.anti_cheat_warning, game.name, guard), R.string.play_anyway, guard) { start(game) }
                }
            }
        }.start()
    }

    private fun start(game: Game) {
        makeRoom()
        GameActivity.play(this, game)
    }

    private fun closeGame() {
        opened = null
        select(R.id.tab_library)
    }

    private fun browse(address: String) {
        mark(R.id.tab_steam)
        visible(R.id.game_page, false)
        openWeb(R.id.tab_steam, address)
    }

    private fun signOut() {
        DownloadService.pause(this)
        Downloads.publish(null)
        hideWeb()
        dropPages(keep = null)
        SteamWeb.clear()
        WebSession.clear()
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

    private fun describe(error: Throwable): Int = when (error) {
        is SteamException -> R.string.error_web_session
        is UnknownHostException, is SocketTimeoutException, is ConnectException -> R.string.error_network
        else -> R.string.error_steam
    }

    private fun visible(id: Int, on: Boolean) {
        view<View>(id).visibility = if (on) View.VISIBLE else View.GONE
    }

    private fun <T : View> view(id: Int): T = findViewById(id)

    private companion object {
        const val STORE = GamePage.STORE
        const val TAB = "tab"
        const val OPENED = "opened"
    }
}
