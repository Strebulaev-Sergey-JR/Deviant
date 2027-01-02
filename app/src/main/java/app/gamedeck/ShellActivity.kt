package app.gamedeck

import app.gamedeck.play.Parts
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
import android.text.format.DateUtils
import android.view.KeyEvent
import android.view.View
import android.view.WindowInsets
import android.view.WindowInsetsController
import android.widget.FrameLayout
import android.widget.LinearLayout
import android.widget.TextView
import android.widget.Toast
import android.window.OnBackInvokedDispatcher
import app.gamedeck.local.ImportJob
import app.gamedeck.local.ImportService
import app.gamedeck.local.Imports
import app.gamedeck.local.LocalLibrary
import app.gamedeck.local.OwnFlow
import app.gamedeck.local.OwnRules
import app.gamedeck.play.AntiCheat
import app.gamedeck.play.GameSettings
import app.gamedeck.play.SteamChoice
import app.gamedeck.play.Programs
import app.gamedeck.play.Facts
import app.gamedeck.play.GameActivity
import app.gamedeck.play.LaunchOptions
import app.gamedeck.play.Report
import app.gamedeck.play.ReportDialog
import app.gamedeck.steam.CallView
import app.gamedeck.steam.Chat
import app.gamedeck.steam.ChatAlerts
import app.gamedeck.steam.ChatWatch
import app.gamedeck.steam.Peer
import app.gamedeck.steam.Ring
import app.gamedeck.steam.SteamPage
import app.gamedeck.steam.steamError
import app.gamedeck.stores.Cookies
import app.gamedeck.stores.Shelf
import app.gamedeck.stores.Store
import app.gamedeck.stores.StoreAccounts
import app.gamedeck.stores.StoreIds
import app.gamedeck.stores.StoreLibrary
import app.gamedeck.stores.StorePage
import app.gamedeck.stores.StoreRefused
import app.gamedeck.stores.StoreSignInActivity
import app.gamedeck.steam.Voice
import app.gamedeck.steam.VoiceScreen
import java.io.File
import java.util.concurrent.Executors

/** The signed-in app: a side rail, the library, the stores and the settings. */
class ShellActivity : Activity() {
    private val tabs = listOf(R.id.tab_library, R.id.tab_steam, R.id.tab_settings)
    private val worker = Executors.newFixedThreadPool(3)
    /** Steam's sign-in, or null where only other stores are connected. */
    private var session: Session? = null
    private var begun = false
    private lateinit var images: Images
    private lateinit var library: LibraryPage
    private lateinit var page: GamePage
    private lateinit var settings: SettingsPage
    private var steam: SteamPage? = null
    private lateinit var stores: StoresPage
    private lateinit var storeSite: StorePage

    /** The store that is open in the middle tab, or null for the choice of them. */
    private var store: Store? = null
    private var tab = R.id.tab_library
    private var opened: Game? = null
    private var optionsOpen = false
    private val asks = WebAsks(this, heard = { steam?.heard() }, refused = { steam?.unheard() })

    /** The question whether to take a call, and the call's own screen. */
    private var ringing: AlertDialog? = null
    private var talk: AlertDialog? = null

    override fun attachBaseContext(base: Context) = super.attachBaseContext(Language.wrap(base))

    /** How the screen was before, until it is that way again. */
    private var before: Bundle? = null

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        Look.apply(this)
        images = Images(File(cacheDir, "art")).also { it.prune() }
        before = savedInstanceState
        // Recreated screens have done what the notification that opened them asked for.
        if (savedInstanceState == null) {
            asked = intent
        } else {
            intent.removeExtra(EXTRA_CHAT)
            intent.removeExtra(Ring.EXTRA_FRIEND)
            intent.removeExtra(EXTRA_JOIN_GAME)
            intent.removeExtra(EXTRA_RESTART)
            intent.removeExtra(EXTRA_TORRENT)
        }
        // The sign-in and the games are read while the screen is being put together.
        worker.execute {
            val saved = SignIn.session ?: SessionStore(this).load()
            val games = Shelf.cached(this, saved?.steamId)
            val others = StoreAccounts.any(this) || LocalLibrary.open(this)
            runOnUiThread {
                when {
                    isFinishing || isDestroyed -> Unit
                    saved == null && !others -> leave()
                    else -> begin(saved, games)
                }
            }
        }
        setContentView(R.layout.activity_shell)
        view<View>(R.id.shell_root).visibility = View.INVISIBLE
        savedInstanceState?.let(own::restore)
    }

    private fun begin(saved: Session?, games: List<Game>) {
        saved?.let(SignIn::adopt)
        session = saved
        begun = true
        library = LibraryPage(this, images, ::openGame, ::play, ::refresh, ::signInAgain, own::add)
        page = GamePage(this, images, worker, session, ::play, ::openOptions, ::browse)
        page.signInAgain = ::signInAgain
        page.own = own
        app.gamedeck.steam.signInAgain = ::signInAgain
        settings = SettingsPage(
            this, session, images, worker, ::openSteam,
            openGame = {
                optionsOpen = false
                openGame(it)
            },
            browse = ::browse, connect = ::connect, disconnect = ::disconnect, pick = asks::pick,
        )
        steam = saved?.let { account ->
            SteamPage(
                this, account, images, worker,
                owned = { appId -> Shelf.owned(this, account.steamId, appId) },
                openGame = ::openGame,
                play = ::play,
                download = ::download,
                leave = ::select,
                asks = asks,
                joinGame = ::join,
                bought = ::refresh,
            )
        }
        before?.getBundle(STEAM)?.let { steam?.restore(it) }
        stores = StoresPage(this, view(R.id.stores_rows), { session }) { chosen ->
            when {
                chosen == Store.LOCAL -> openOwnGames()
                connected(chosen) -> open(chosen)
                else -> connect(chosen)
            }
        }
        storeSite = StorePage(this) { refresh() }
        store = before?.getString(STORE)?.let { key -> Store.entries.firstOrNull { it.key == key } }
            ?.takeIf(::connected)
        arrange(resources.configuration)

        tabs.forEach { id ->
            view<View>(id).setOnClickListener {
                // Tapping the open tab again goes back to where it starts.
                if (id == tab && id == R.id.tab_library) {
                    opened = null
                    optionsOpen = false
                }
                // The middle tab always begins with the choice of a store.
                if (id == R.id.tab_steam) store = null
                select(id)
            }
        }
        view<View>(R.id.game_back).setOnClickListener { closeGame() }
        view<View>(R.id.options_back).setOnClickListener { closeOptions() }
        view<View>(R.id.call_bar).setOnClickListener { showTalk() }
        view<View>(R.id.game_bar).setOnClickListener { returnToGame() }
        view<View>(R.id.game_bar_quit).setOnClickListener { askToQuit() }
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
        answerCall()
        joinAsked()
        restartAsked()
        view<View>(R.id.shell_root).visibility = View.VISIBLE
        refresh()
        ImportService.resume(this)
        SignIn.renewIfDue(this)
        getReady()
        if (started) follow()
        arrive()
    }

    /** There from the start: a picker's answer can come before the app is put together again. */
    private val own by lazy { OwnFlow(this, worker, changed = ::showImport, added = ::openOwn) }

    /** The import that the library was last shown with, and what was last asked of the player for it. */
    private var importShown: String? = null
    private var importAsked: String? = null

    /** The game that is being added has come further, or is there, or is gone. */
    private fun showImport() {
        if (!begun) return
        val job = ImportJob.current(this)
        val now = job?.let { "${it.key} ${it.stage}" }
        if (now != importShown) {
            importShown = now
            library.show(Shelf.cached(this, session?.steamId), loading = false)
            if (opened?.appId == OwnRules.PENDING) {
                opened = job?.let { Shelf.owned(this, session?.steamId, OwnRules.PENDING) }
                    ?: Imports.finished.takeIf { it != 0 }?.let { Shelf.owned(this, session?.steamId, it) }
                opened?.let { page.show(it) }
                select(tab)
            }
        } else {
            library.downloadsChanged()
        }
        if (opened != null) page.refresh()
        // Asked once, and again by the button on the game's page.
        val waits = job?.stage in setOf(
            ImportJob.Stage.PROGRAM, ImportJob.Stage.REPLACE, ImportJob.Stage.INSTALL, ImportJob.Stage.FOLDER, ImportJob.Stage.POINT,
        )
        if (job?.stage == ImportJob.Stage.INSTALLING) own.installed()
        if (waits && now != importAsked && started) {
            importAsked = now
            own.attend()
        }
    }

    /** A game that is being added, or has just been added. */
    private fun openOwn(appId: Int) {
        if (!begun) return
        val game = Shelf.owned(this, session?.steamId, appId) ?: return
        optionsOpen = false
        library.show(Shelf.cached(this, session?.steamId), loading = false)
        openGame(game)
    }

    /** "My games" among the stores: the library with only these, or the way to add the first. */
    private fun openOwnGames() {
        if (LocalLibrary.all(this).none { !it.deleted } && ImportJob.current(this) == null) return own.add()
        opened = null
        optionsOpen = false
        library.only(Store.LOCAL)
        select(R.id.tab_library)
    }

    /** Steam's sign-in counts also where the phone could not save it: the app goes by the one in memory. */
    private fun connected(store: Store) = if (store == Store.STEAM) session != null else StoreAccounts.connected(this, store)

    /** What a notification about a download opened the app with, until it is done. */
    private var asked: Intent? = null

    override fun onNewIntent(intent: Intent) {
        super.onNewIntent(intent)
        setIntent(intent)
        asked = intent
        if (begun) {
            arrive()
            openChat()
            answerCall()
            joinAsked()
            restartAsked()
        }
    }

    /** Opens the game of a notification, and starts it if that was asked for. */
    private fun arrive() {
        val intent = asked ?: return
        asked = null
        intent.getStringExtra(EXTRA_TORRENT)?.let {
            intent.removeExtra(EXTRA_TORRENT)
            // Another app may hand one over while a game waits behind this one.
            if (GameActivity.running(this)) quitFor { own.link(it) } else own.link(it)
            return
        }
        val appId = intent.getIntExtra(EXTRA_GAME, 0)
        if (appId == 0) return
        val game = Shelf.owned(this, session?.steamId, appId) ?: return
        optionsOpen = false
        openGame(game)
        if (intent.action == OPTIONS) openOptions(game)
        if (intent.action != PLAY || !Games.installed(this, appId)) return
        if (!GameActivity.running(this)) return play(game)
        // A game that failed asks to be started again while its process is still on the way out.
        window.decorView.postDelayed({ if (!isDestroyed && !GameActivity.running(this)) play(game) }, 1000)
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

    /** A message's notification was pressed. */
    private fun openChat() {
        val friend = intent.getLongExtra(EXTRA_CHAT, 0)
        if (friend == 0L) return
        intent.removeExtra(EXTRA_CHAT)
        val steam = steam ?: return
        open(Store.STEAM)
        steam.openChat(Peer(friend, intent.getLongExtra(EXTRA_ROOM, 0)), intent.getStringExtra(EXTRA_CHAT_NAME).orEmpty())
    }

    private fun open(chosen: Store) {
        store = chosen
        select(R.id.tab_steam)
    }

    /** A game asked from its own menu to be quit and started anew. */
    private fun restartAsked() {
        val appId = intent.getIntExtra(EXTRA_RESTART, 0)
        if (appId == 0) return
        intent.removeExtra(EXTRA_RESTART)
        val game = Shelf.owned(this, session?.steamId, appId) ?: return
        quitThen { launch(game, "") }
    }

    /** An invitation taken in a game, which only this side of the app can act on. */
    private fun joinAsked() {
        val appId = intent.getIntExtra(EXTRA_JOIN_GAME, 0)
        if (appId == 0) return
        intent.removeExtra(EXTRA_JOIN_GAME)
        // The game's page in the store is where one that is not owned leads.
        val steam = steam ?: return
        if (Shelf.owned(this, session?.steamId, appId) == null) open(Store.STEAM)
        steam.join(appId, intent.getStringExtra(EXTRA_JOIN_CONNECT).orEmpty())
    }

    override fun onConfigurationChanged(newConfig: Configuration) {
        super.onConfigurationChanged(newConfig)
        if (begun) arrange(newConfig)
    }

    override fun onSaveInstanceState(outState: Bundle) {
        super.onSaveInstanceState(outState)
        own.save(outState)
        before?.let { return outState.putAll(it) }
        outState.putInt(TAB, tab)
        outState.putInt(OPENED, opened?.appId ?: 0)
        steam?.let { outState.putBundle(STEAM, it.save()) }
        outState.putString(STORE, store?.key)
    }

    private fun arrange(config: Configuration) {
        arrangeShell(
            view(R.id.shell_root), view<LinearLayout>(R.id.rail), view(R.id.content),
            view(R.id.header), view(R.id.search_row), view(R.id.search), config.isPortrait,
        )
        arrangeGame(view(R.id.game_columns), view(R.id.game_about), view(R.id.game_actions), config.isPortrait)
    }

    /** Android lets an app begin such work only while it is looked at. */
    private var started = false

    override fun onStart() {
        super.onStart()
        started = true
        if (begun) follow()
    }

    /** Keeps what is on view up to date, for as long as it is. */
    private fun follow() {
        steam?.resume()
        Updater.bind(this, view(R.id.update))
        Downloads.listener = ::showDownload
        showDownload()
        Imports.listener = ::showImport
        showImport()
        WindowsTest.listener = settings::showWindowsTest
        settings.showWindowsTest()
        Ring.screen = ::ring
        watchBars.run()
    }

    /** What the bars over the app tell of changes without the app being told: it is looked at each second. */
    private val watchBars = object : Runnable {
        override fun run() {
            val bars = window.decorView
            bars.removeCallbacks(this)
            val call = Voice.current(this@ShellActivity)
            view<TextView>(R.id.call_bar).run {
                visibility = if (call == null) View.GONE else View.VISIBLE
                if (call != null) {
                    val time = if (call.since == 0L) {
                        getString(R.string.call_calling)
                    } else {
                        DateUtils.formatElapsedTime((System.currentTimeMillis() - call.since) / 1000)
                    }
                    text = listOf(call.name ?: getString(R.string.steam_voice_on), time).joinToString(" · ")
                }
            }
            val game = waitingGame()
            view<View>(R.id.game_bar).visibility = if (game == null) View.GONE else View.VISIBLE
            if (game != null) view<TextView>(R.id.game_bar_name).text = game.second
            bars.postDelayed(this, 1000)
        }
    }

    /** The number and name of the game that runs behind the app, if one does. */
    private fun waitingGame(): Pair<Int, String>? {
        val ran = GameActivity.lastRun(this)
        if (!ran.isFile || !GameActivity.running(this)) return null
        val said = runCatching { ran.readText() }.getOrNull() ?: return null
        return (said.substringBefore('\n').toIntOrNull() ?: return null) to said.substringAfter('\n')
    }

    private fun showTalk() {
        val frame = FrameLayout(this)
        val dialog = AlertDialog.Builder(this).setView(frame).create()
        // Steam's page of the call is there only for one that was begun on it.
        val onSteam = if (Voice.line is VoiceScreen) {
            {
                dialog.dismiss()
                open(Store.STEAM)
                steam?.chatPage()
                Unit
            }
        } else {
            null
        }
        frame.addView(CallView(frame, onSteam, over = { dialog.dismiss() }).view)
        talk?.dismiss()
        talk = dialog
        dialog.show()
        dialog.window?.run {
            // The call's own card is the window that is seen.
            setBackgroundDrawableResource(android.R.color.transparent)
            insetsController?.systemBarsBehavior = WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE
            insetsController?.hide(WindowInsets.Type.systemBars())
        }
    }

    /** A friend is calling while the app is on view. */
    private fun ring(call: Ring.Call?) {
        ringing?.dismiss()
        ringing = null
        if (call == null || isFinishing || !begun) return
        ringing = AlertDialog.Builder(this)
            .setMessage(getString(R.string.call_incoming, call.name))
            .setPositiveButton(R.string.call_accept) { _, _ -> answer(call.friend, call.name) }
            .setNegativeButton(R.string.call_decline) { _, _ -> call.decline(this) }
            .setCancelable(false)
            .showFullscreen()
    }

    private fun answer(friend: Long, name: String) {
        Ring.stop(this)
        val steam = steam ?: return
        open(Store.STEAM)
        steam.chatPage(friend, call = true, name = name)
    }

    /** A call's notification was pressed to take it. */
    private fun answerCall() {
        val friend = intent.getLongExtra(Ring.EXTRA_FRIEND, 0)
        if (friend == 0L) return
        intent.removeExtra(Ring.EXTRA_FRIEND)
        answer(friend, intent.getStringExtra(Ring.EXTRA_NAME).orEmpty())
    }

    override fun onResume() {
        super.onResume()
        if (begun) window.decorView.postDelayed({ if (!isDestroyed) own.installed() }, AFTER_GAME)
        // The game's process may still be on its way out when this screen comes back.
        window.decorView.postDelayed(::reportEndedGame, 1000)
        window.decorView.postDelayed(::resumeDownload, 1000)
        window.decorView.postDelayed(::resumeMessages, 1000)
        // A game's last saves may still be on their way when it has only just been left.
        for (wait in longArrayOf(1000, 10_000)) window.decorView.postDelayed(::lookAtSaves, wait)
    }

    private fun lookAtSaves() {
        if (::page.isInitialized && opened != null && !isDestroyed) page.look()
    }

    /** A download that made way for a game goes on once no game is left. */
    private fun resumeDownload() {
        val (appId, name) = heldDownload ?: return
        if (isFinishing || isDestroyed || GameActivity.running(this)) return
        heldDownload = null
        DownloadService.start(this, appId, name)
    }

    /** The service for messages was stopped for a game, which may also have ended by a crash. */
    private fun resumeMessages() {
        if (isFinishing || isDestroyed || session == null || Look.steamOriginal(this) || GameActivity.running(this)) return
        ChatWatch.start(this)
    }

    /** A game whose desktop closes takes its process with it, so it is here that this gets said. */
    private fun reportEndedGame() {
        // An installer is no game to send a report of; what became of it is asked elsewhere.
        val left = GameActivity.lastRun(this)
        if (left.isFile && left.readText().startsWith("${OwnRules.PENDING}\n") && !GameActivity.running(this)) left.delete()
        val lastRun = GameActivity.lastRun(this)
        if (isFinishing || isDestroyed || !lastRun.isFile || GameActivity.running(this)) return
        // The game's number, where the app still knows the game, and its name.
        val ran = lastRun.readText()
        val name = ran.substringAfter('\n')
        // Read from the file's time, so before it goes.
        val broke = GameActivity.endedBadly(this)
        val memory = GameActivity.outOfMemory(this)
        lastRun.delete()
        // A game the player left by its own menu is nothing to report.
        if (!broke) return
        // Another start writes over what this run left.
        val app = applicationContext
        val appId = ran.substringBefore('\n').toIntOrNull()
        val game = if (appId == null || !begun) null else Shelf.owned(this, session?.steamId, appId)
        kotlin.concurrent.thread {
            Report.keepBad(app)
            // A start that came to nothing is made again at once, with other choices.
            val again = game != null && !memory && run {
                Parts.judge(app, File(app.filesDir, "wine/wine.log"))
                Parts.takeAgain(app, game.appId)
            }
            runOnUiThread {
                if (isFinishing || isDestroyed || GameActivity.running(this)) return@runOnUiThread
                if (again && game != null) {
                    Toast.makeText(this, R.string.retry_other_settings, Toast.LENGTH_LONG).show()
                    play(game)
                } else {
                    sayEnded(name, appId, game, memory)
                }
            }
        }
    }

    private fun sayEnded(name: String, appId: Int?, game: Game?, memory: Boolean) {
        val dialog = AlertDialog.Builder(this)
            .setMessage(getString(if (memory) R.string.closed_for_memory else R.string.closed_early, name))
            .setPositiveButton(R.string.send_report) { _, _ -> Report.send(this, name) }
            .setNegativeButton(R.string.close, null)
        // Number 0 is Steam's own window.
        if (appId == 0) dialog.setNeutralButton(R.string.play_again) { _, _ -> openSteam() }
        else if (game != null) dialog.setNeutralButton(R.string.play_again) { _, _ -> play(game) }
        dialog.showFullscreen()
    }

    override fun onDestroy() {
        app.gamedeck.steam.signInAgain = null
        talk?.dismiss()
        worker.shutdownNow()
        steam?.drop(everything = true)
        if (::storeSite.isInitialized) storeSite.drop()
        images.close()
        super.onDestroy()
    }

    override fun onTrimMemory(level: Int) {
        super.onTrimMemory(level)
        if (level >= ComponentCallbacks2.TRIM_MEMORY_BACKGROUND) trim()
    }

    /** Gives up the pictures and the pages that are not being looked at. */
    private fun trim() {
        images.trim()
        steam?.trim()
        if (::storeSite.isInitialized && (tab != R.id.tab_steam || store == Store.STEAM)) storeSite.drop()
    }

    override fun onStop() {
        started = false
        Updater.unbind(view(R.id.update))
        Downloads.listener = null
        Imports.listener = null
        WindowsTest.listener = null
        Ring.screen = null
        ring(null)
        window.decorView.removeCallbacks(watchBars)
        steam?.pause()
        // Where this process stays beside a game, for a download or a call, it keeps as little as it can.
        if (GameActivity.running(this)) trim()
        super.onStop()
        // A moment later it is clear whether the app was closed or only left.
        val app = applicationContext
        Handler(Looper.getMainLooper()).postDelayed({ LauncherIcon.followWhenClosed(app) }, 1000)
    }

    override fun onWindowFocusChanged(hasFocus: Boolean) {
        super.onWindowFocusChanged(hasFocus)
        if (hasFocus) goFullscreen()
    }

    @Deprecated("Only called below Android 13")
    override fun onBackPressed() = back()

    /** Shoulder buttons of a gamepad move between tabs. */
    override fun onKeyDown(keyCode: Int, event: KeyEvent): Boolean {
        if (!begun) return super.onKeyDown(keyCode, event)
        val step = when (keyCode) {
            KeyEvent.KEYCODE_BUTTON_L1 -> -1
            KeyEvent.KEYCODE_BUTTON_R1 -> 1
            else -> return super.onKeyDown(keyCode, event)
        }
        val next = tabs[(tabs.indexOf(tab) + step + tabs.size) % tabs.size]
        if (next == R.id.tab_steam) store = null
        select(next)
        return true
    }

    private fun back() {
        when {
            !begun -> finish()
            tab == R.id.tab_steam && store == Store.STEAM && steam?.back() == true -> Unit
            tab == R.id.tab_steam && (store == Store.EPIC || store == Store.GOG) && storeSite.back() -> Unit
            // From a store back to the choice of one.
            tab == R.id.tab_steam && store != null -> {
                store = null
                select(R.id.tab_steam)
            }
            optionsOpen && tab == R.id.tab_library -> closeOptions()
            opened != null && tab == R.id.tab_library -> closeGame()
            // A search in the library is cleared before the app is left.
            tab == R.id.tab_library && opened == null && library.back() -> Unit
            tab != R.id.tab_library -> select(R.id.tab_library)
            // Leaving in the middle of a talk puts the app aside, so that the talk goes on.
            steam?.talking == true -> moveTaskToBack(true)
            else -> finish()
        }
    }

    override fun onActivityResult(requestCode: Int, resultCode: Int, data: Intent?) {
        if (requestCode == STORE_SIGN_IN) {
            if (resultCode == RESULT_OK && begun) {
                settings.refresh()
                stores.refresh()
                library.show(Shelf.cached(this, session?.steamId), loading = true)
                refresh()
            }
            return
        }
        if (own.picked(requestCode, resultCode, data)) return
        if (ModsDialog.picked(this, requestCode, resultCode, data)) return
        asks.chosen(requestCode, resultCode, data)
        ReportDialog.picked(this, requestCode, resultCode, data)
    }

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
        val middle = id == R.id.tab_steam
        visible(R.id.stores_page, middle && store == null)
        if (middle && store == null) stores.refresh()
        if (middle && store == Store.STEAM) steam?.show() else steam?.hide()
        val site = store?.takeIf { middle && it != Store.STEAM }
        if (site != null) storeSite.show(site) else storeSite.hide()
    }

    private fun mark(id: Int) {
        tab = id
        tabs.forEach { view<View>(it).isSelected = it == id }
    }

    private fun refresh() {
        // With a saved list on screen the update happens quietly.
        library.show(null, loading = true)
        val app = applicationContext
        val account = session
        val others = listOf(Store.EPIC, Store.GOG).filter { StoreAccounts.connected(this, it) }
        worker.execute {
            var problem: Int? = null
            var words: String? = null
            fun tell(loading: Boolean) {
                val games = Shelf.cached(app, account?.steamId)
                val steamProblem = problem
                val storeWords = words
                runOnUiThread {
                    if (!isDestroyed) library.show(games, loading, steamProblem, storeWords)
                }
            }
            if (account != null) {
                runCatching { Library.fetch(app, account) { tell(loading = true) } }.onFailure { problem = steamError(it) }
                tell(loading = others.isNotEmpty())
            }
            for (other in others) {
                runCatching { StoreLibrary.fetch(app, other) }.onFailure {
                    val why = if (it is StoreRefused) R.string.error_store_library_refused else R.string.error_store_library
                    words = getString(why, other.label(this))
                }
            }
            if (others.isNotEmpty() || account == null) tell(loading = false)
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
        askForMobileData()
    }

    /** The game for which it was asked, once each time Wi-Fi is gone, whether to go on over mobile data. */
    private var askedMobile = 0

    private fun askForMobileData() {
        val waiting = Downloads.current?.takeIf { it.waiting }
        if (waiting == null) {
            askedMobile = 0
            return
        }
        if (askedMobile == waiting.appId) return
        askedMobile = waiting.appId
        val rest = Outlook.of(waiting.appId)?.download?.let { if (waiting.total > 0) it * (waiting.total - waiting.done) / waiting.total else it }
            ?: (waiting.total - waiting.done)
        val question = if (rest > 0) getString(R.string.wifi_gone_size, waiting.name, size(rest)) else getString(R.string.wifi_gone, waiting.name)
        ask(question, R.string.use_mobile_data) { DownloadService.start(this, waiting.appId, waiting.name, mobile = true) }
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
        // One game at a time: what runs is gone back to, or has to be closed first.
        waitingGame()?.let { return if (it.first == 0) returnToGame() else startInstead(it.second, "Steam", ::openSteam) }
        if (!Phone.canPlay) {
            notice(getString(Phone.verdict))
            return
        }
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
    private fun makeRoom(playing: Int = 0) {
        steam?.drop()
        if (::storeSite.isInitialized) storeSite.drop()
        images.trim()
        // The player may want it to go on, but never under the feet of the game being updated.
        Downloads.current?.takeIf { it.busy && (it.appId == playing || !DownloadQueue.duringGames(this)) }?.let {
            heldDownload = it.appId to it.name
            DownloadService.pause(this)
            DownloadService.sayPaused(this, it.appId, it.name)
            Toast.makeText(this, getString(R.string.download_held_name, it.name), Toast.LENGTH_LONG).show()
        }
    }

    private fun play(game: Game) = launch(game, "")

    private fun join(game: Game, connect: String) {
        // One that already runs would only come back to the front, without what takes it to the friend.
        if (!GameActivity.running(this)) return launch(game, connect)
        val running = waitingGame() ?: return quitFor { launch(game, connect) }
        val same = running.first == game.appId
        val dialog = AlertDialog.Builder(this)
            .setMessage(
                if (same) getString(R.string.join_running, game.name)
                else getString(R.string.join_other, running.second, game.name),
            )
            .setPositiveButton(if (same) R.string.join_restart else R.string.join_quit) { _, _ -> quitThen { launch(game, connect) } }
            .setNegativeButton(android.R.string.cancel, null)
        if (same) dialog.setNeutralButton(R.string.join_back) { _, _ -> returnToGame() }
        dialog.showFullscreen(AlertDialog.BUTTON_POSITIVE)
    }

    /** Offers to close [running] so that [next] can start. */
    private fun startInstead(running: String, next: String, then: () -> Unit) =
        quitFor(getString(R.string.other_running, running, next), R.string.quit_and_start, then)

    private fun askToQuit() {
        AlertDialog.Builder(this)
            .setMessage(R.string.quit_question)
            .setPositiveButton(R.string.quit_game) { _, _ -> quitThen { watchBars.run() } }
            .setNegativeButton(android.R.string.cancel, null)
            .showFullscreen(AlertDialog.BUTTON_POSITIVE)
    }

    private fun launch(game: Game, join: String) {
        waitingGame()?.let {
            return if (it.first == game.appId && join.isEmpty()) returnToGame() else startInstead(it.second, game.name) { launch(game, join) }
        }
        if (!Phone.canPlay) {
            notice(getString(Phone.verdict))
            return
        }
        if (LocalLibrary.find(this, game.appId)?.warned == false) {
            return ask(getString(R.string.own_warning, game.name), R.string.own_warning_do, game.name) {
                LocalLibrary.change(this, game.appId) { it.copy(warned = true) }
                launch(game, join)
            }
        }
        // Looks through the game's folders, which takes a moment for a large one.
        Thread {
            val guard = AntiCheat.found(applicationContext, game.appId)
            val disc = Facts.of(applicationContext, game.appId).disc
            val offline = if (guard == null) null else Programs.offline(applicationContext, game.appId)
            val others = SteamChoice.asks(applicationContext, game.appId)
            runOnUiThread {
                if (isFinishing || isDestroyed) return@runOnUiThread
                fun steam(offline: Boolean) =
                    if (others && !offline) askWhichSteam(game) { start(game, join, offline) } else start(game, join, offline)
                // A game with anti-cheat may have a way of starting without it: which one is the player's choice.
                fun guarded() {
                    if (offline == null) return steam(false)
                    AlertDialog.Builder(this).setTitle(game.name)
                        .setPositiveButton(R.string.play_offline) { _, _ -> steam(true) }
                        .setNeutralButton(R.string.play) { _, _ -> steam(false) }
                        .setNegativeButton(android.R.string.cancel, null)
                        .showFullscreen()
                }
                if (disc == null) guarded() else ask(getString(R.string.disc_protection_warning, game.name, disc), R.string.play_anyway, disc) { guarded() }
            }
        }.start()
    }

    /** On a phone with little memory Valve's client is the player's choice, not the app's. */
    private fun askWhichSteam(game: Game, start: () -> Unit) {
        AlertDialog.Builder(this).setTitle(game.name).setMessage(R.string.with_others_question)
            .setPositiveButton(R.string.with_others_full) { _, _ ->
                GameSettings.load(this, game.appId).copy(fullSteam = true).save(this, game.appId)
                start()
            }
            .setNegativeButton(R.string.with_others_alone) { _, _ ->
                SteamChoice.playsAlone(this, game.appId)
                start()
            }
            .showFullscreen()
    }

    private fun start(game: Game, join: String, offline: Boolean = false) {
        makeRoom(game.appId)
        GameActivity.play(this, game, join, offline)
    }

    /** A game asked for on its page in the store: the game's own screen shows how it goes. */
    private fun download(game: Game) {
        openGame(game)
        fun start() = download(game.appId, game.name, Outlook.of(game.appId)?.download ?: 0)
        // On data that costs, the question names the size, so that is found out first.
        val metered = getSystemService(ConnectivityManager::class.java).isActiveNetworkMetered
        if (!metered || Outlook.of(game.appId) != null) return start()
        Outlook.ask(this, session, game.appId) { if (!isFinishing && !isDestroyed) start() }
    }

    private fun closeGame() {
        opened = null
        select(R.id.tab_library)
    }

    private fun browse(address: String) {
        val steam = steam ?: return
        val from = tab
        mark(R.id.tab_steam)
        store = Store.STEAM
        visible(R.id.library_page, false)
        visible(R.id.stores_page, false)
        storeSite.hide()
        visible(R.id.game_page, false)
        visible(R.id.options_page, false)
        visible(R.id.settings_page, false)
        steam.open(address, from)
    }

    /** Signs out of Steam. What the other stores have stays. */
    private fun signOut() {
        // A game set aside still plays under this account.
        if (GameActivity.running(this)) return quitFor { signOut() }
        val others = StoreAccounts.any(this)
        dropDownloads(Store.STEAM)
        Voice.leave(this)
        Ring.stop(this)
        Outlook.clear()
        ChatWatch.stop(this)
        ChatAlerts.clearAll(this)
        steam?.drop(everything = true)
        steam?.forget()
        Chat.forget()
        clearSteamWeb(others)
        WebSession.clear(this)
        Library.clear(this)
        Profile.clear(this)
        images.close()
        File(cacheDir, "art").deleteRecursively()
        // With another store connected this comes back as the app without Steam.
        SignIn.signOut(this) { leave() }
    }

    private fun clearSteamWeb(others: Boolean) = if (others) Cookies.forget(Store.STEAM) else SteamWeb.clear()

    /** Takes the downloads of one store's games out of the way, and goes on with the others. */
    private fun dropDownloads(gone: Store) {
        val going = Downloads.current?.appId ?: DownloadQueue.going(this)?.appId
        DownloadQueue.drop(this, gone)
        heldDownload?.takeIf { StoreIds.store(it.first) == gone }?.let { heldDownload = null }
        if (going == null || StoreIds.store(going) != gone) return
        DownloadService.pause(this, forget = true)
        Downloads.publish(null)
        DownloadQueue.all(this).firstOrNull()?.let { DownloadService.start(this, it.first, it.second) }
    }

    private fun connect(chosen: Store) {
        if (chosen == Store.STEAM) {
            startActivity(Intent(this, SignInActivity::class.java).putExtra(SignInActivity.STEAM, true))
            finish()
        } else {
            startActivityForResult(StoreSignInActivity.intent(this, chosen), STORE_SIGN_IN)
        }
    }

    /** Signs out of one store: only its games and its line go. */
    private fun disconnect(gone: Store) {
        if (gone == Store.STEAM) return signOut()
        if (GameActivity.running(this)) return quitFor { disconnect(gone) }
        dropDownloads(gone)
        StoreAccounts.clear(this, gone)
        StoreLibrary.clear(this, gone)
        if (gone == Store.GOG) Avatar.forgetGog(this)
        Cookies.forget(gone)
        Outlook.clear()
        if (opened?.let { StoreIds.store(it.appId) } == gone) {
            opened = null
            optionsOpen = false
        }
        if (store == gone) {
            store = null
            storeSite.drop()
        }
        // From the last one, to the choice of stores.
        if (session == null && !StoreAccounts.any(this) && !LocalLibrary.open(this)) return leave()
        settings.refresh()
        library.show(Shelf.cached(this, session?.steamId), loading = false)
    }

    /** A new sign-in where Steam refuses the saved one: unlike signing out, the queue and the library stay. */
    private fun signInAgain() {
        if (GameActivity.running(this)) return quitFor { signInAgain() }
        DownloadService.pause(this, forget = true, resumable = true)
        heldDownload = null
        Voice.leave(this)
        Ring.stop(this)
        Outlook.clear()
        ChatWatch.stop(this)
        ChatAlerts.clearAll(this)
        steam?.drop(everything = true)
        steam?.forget()
        Chat.forget()
        clearSteamWeb(StoreAccounts.any(this))
        WebSession.clear(this)
        SignIn.signOut(this) {
            startActivity(Intent(this, SignInActivity::class.java).putExtra(SignInActivity.STEAM, true))
            finish()
        }
    }

    private fun leave() {
        startActivity(Intent(this, SignInActivity::class.java))
        finish()
    }

    private fun visible(id: Int, on: Boolean) {
        view<View>(id).run {
            if (on && visibility != View.VISIBLE) rise()
            visibility = if (on) View.VISIBLE else View.GONE
        }
    }

    private fun <T : View> view(id: Int): T = findViewById(id)

    companion object {
        /** The friend or group whose conversation to open, its channel for a group, and its name. */
        const val EXTRA_CHAT = "chat"
        const val EXTRA_ROOM = "room"
        const val EXTRA_CHAT_NAME = "chat_name"

        /** Told to the game's screen: close the game. */
        const val EXTRA_QUIT = "quit"
        private const val EXTRA_JOIN_GAME = "join_game"
        private const val EXTRA_RESTART = "restart_game"
        private const val EXTRA_JOIN_CONNECT = "join_connect"
        private const val TAB = "tab"
        private const val OPENED = "opened"
        private const val STEAM = "steam"
        private const val STORE = "store"
        private const val STORE_SIGN_IN = 44
        /** By when the game's process, which ends itself, is gone. */
        private const val AFTER_GAME = 1500L

        /** What a notification opens the app with: a game's number, and to see it or to play it. */
        /** A magnet link or the address of a .torrent file that another app opened. */
        const val EXTRA_TORRENT = "torrent"
        const val EXTRA_GAME = "game"
        const val SHOW = "show"
        const val PLAY = "play"
        const val OPTIONS = "options"

        /** Opens the app to quit the running game [appId] and start it again. */
        fun restarting(context: Context, appId: Int): Intent = Intent(context, ShellActivity::class.java)
            .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK or Intent.FLAG_ACTIVITY_REORDER_TO_FRONT or Intent.FLAG_ACTIVITY_SINGLE_TOP)
            .putExtra(EXTRA_RESTART, appId)

        /** Opens the app to take a friend's invitation into [appId] from inside a game. */
        fun joining(context: Context, appId: Int, connect: String): Intent = Intent(context, ShellActivity::class.java)
            .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK or Intent.FLAG_ACTIVITY_REORDER_TO_FRONT or Intent.FLAG_ACTIVITY_SINGLE_TOP)
            .putExtra(EXTRA_JOIN_GAME, appId)
            .putExtra(EXTRA_JOIN_CONNECT, connect)
    }
}
