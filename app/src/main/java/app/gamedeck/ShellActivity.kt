package app.gamedeck

import android.app.Activity
import android.app.AlertDialog
import android.content.ClipData
import android.content.ClipboardManager
import android.content.ComponentCallbacks2
import android.content.Intent
import android.content.res.Configuration
import android.net.ConnectivityManager
import android.os.Build
import android.os.Bundle
import android.text.Editable
import android.text.TextWatcher
import android.text.format.Formatter
import android.view.KeyEvent
import android.view.View
import android.view.ViewGroup
import android.webkit.WebView
import android.widget.BaseAdapter
import android.widget.Button
import android.widget.EditText
import android.widget.FrameLayout
import android.widget.GridView
import android.widget.ImageView
import android.widget.LinearLayout
import android.widget.ProgressBar
import android.widget.TextView
import android.widget.Toast
import android.window.OnBackInvokedDispatcher
import app.gamedeck.play.AntiCheat
import app.gamedeck.play.GameActivity
import app.gamedeck.play.Report
import app.gamedeck.play.showLaunchOptions
import java.io.File
import java.net.ConnectException
import java.net.SocketTimeoutException
import java.net.UnknownHostException
import java.text.DateFormat
import java.util.Date
import java.util.Locale
import java.util.concurrent.Executors

/** The signed-in app: a side rail, the native library, and Steam's pages for everything else. */
class ShellActivity : Activity() {
    private enum class Sort(val label: Int) { RECENT(R.string.sort_recent), NAME(R.string.sort_name), TIME(R.string.sort_time) }

    private val tabs = listOf(R.id.tab_library, R.id.tab_steam, R.id.tab_settings)
    private val worker = Executors.newFixedThreadPool(3)
    private lateinit var session: Session
    private lateinit var images: Images
    /** One page per tab, kept so that switching back is instant. [web] is the one on screen. */
    private val pages = mutableMapOf<Int, WebView>()
    private val loading = mutableSetOf<WebView>()
    private var web: WebView? = null
    private var tab = R.id.tab_library
    private var games = emptyList<Game>()
    private var shown = emptyList<Game>()
    private var sort = Sort.RECENT
    private var opened: Game? = null

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        val saved = SignIn.session ?: SessionStore(this).load()
        if (saved == null) {
            leave()
            return
        }
        session = saved
        images = Images(File(cacheDir, "art"))
        setContentView(R.layout.activity_shell)
        arrange(resources.configuration)

        tabs.forEach { id -> view<View>(id).setOnClickListener { select(id) } }
        setUpLibrary()
        setUpAccount()
        setUpDownloads()
        view<TextView>(R.id.phone_chip).text = Phone.chip
        view<TextView>(R.id.phone_verdict).setText(Phone.verdict)
        setUpWindowsTest()
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
            onBackInvokedDispatcher.registerOnBackInvokedCallback(OnBackInvokedDispatcher.PRIORITY_DEFAULT) { back() }
        }

        show(Library.cached(this, session.steamId))
        select(R.id.tab_library)
        refresh()
        SignIn.renewIfDue(this)
        // The store is the slowest page, so it starts loading before it is asked for.
        view<View>(R.id.web_frame).postDelayed({ if (!isDestroyed && !GameActivity.running(this)) prepare(R.id.tab_steam, "$STORE/") }, 1500)
    }

    override fun onConfigurationChanged(newConfig: Configuration) {
        super.onConfigurationChanged(newConfig)
        if (::session.isInitialized) arrange(newConfig)
    }

    private fun arrange(config: Configuration) = arrangeShell(
        view(R.id.shell_root), view<LinearLayout>(R.id.rail), view(R.id.content),
        view(R.id.header), view(R.id.search_row), view(R.id.search), config.isPortrait,
    )

    override fun onStart() {
        super.onStart()
        if (!::session.isInitialized) return
        web?.onResume()
        Updater.bind(this, view(R.id.update))
        Downloads.listener = ::showDownload
        showDownload()
        WindowsTest.listener = ::showWindowsTest
        showWindowsTest()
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
            .show()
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
        val page = web
        when {
            page != null && page.canGoBack() -> page.goBack()
            opened != null && tab == R.id.tab_library -> closeGame()
            tab != R.id.tab_library -> select(R.id.tab_library)
            else -> finish()
        }
    }

    private fun select(id: Int) {
        val again = tab == id
        mark(id)
        visible(R.id.library_page, id == R.id.tab_library && opened == null)
        visible(R.id.game_page, id == R.id.tab_library && opened != null)
        visible(R.id.settings_page, id == R.id.tab_settings)
        val page = pages[R.id.tab_steam]
        when {
            id != R.id.tab_steam -> hideWeb()
            // Tapping the open tab again goes back to the store.
            again || page == null -> openWeb(id, "$STORE/")
            else -> showPage(page)
        }
    }

    private fun mark(id: Int) {
        tab = id
        tabs.forEach { view<View>(it).isSelected = it == id }
    }

    private fun page(key: Int): WebView = pages[key] ?: SteamWeb.create(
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
        visible(R.id.web_error, false)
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
        val page = page(key)
        loading += page
        showPage(page)
        load(page, address)
    }

    private fun prepare(key: Int, address: String) {
        if (pages[key] == null) load(page(key), address)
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
                        visible(R.id.web_error, true)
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

    private fun setUpLibrary() {
        view<GridView>(R.id.grid).apply {
            adapter = gamesAdapter
            setOnItemClickListener { _, _, position, _ -> openGame(shown[position]) }
        }
        view<Button>(R.id.sort).setOnClickListener {
            sort = Sort.entries[(sort.ordinal + 1) % Sort.entries.size]
            filter()
        }
        view<View>(R.id.refresh).setOnClickListener { refresh() }
        view<EditText>(R.id.search).addTextChangedListener(object : TextWatcher {
            override fun beforeTextChanged(s: CharSequence?, start: Int, count: Int, after: Int) = Unit
            override fun onTextChanged(s: CharSequence?, start: Int, before: Int, count: Int) = filter()
            override fun afterTextChanged(s: Editable?) = Unit
        })
        view<View>(R.id.resume).setOnClickListener { games.maxByOrNull { it.lastPlayed }?.let(::openGame) }
        view<View>(R.id.game_back).setOnClickListener { closeGame() }
        view<Button>(R.id.game_store).setOnClickListener { openGamePage("$STORE/app/") }
        view<Button>(R.id.game_hub).setOnClickListener { openGamePage("$COMMUNITY/app/") }
    }

    private val gamesAdapter = object : BaseAdapter() {
        override fun getCount() = shown.size
        override fun getItem(position: Int) = shown[position]
        override fun getItemId(position: Int) = shown[position].appId.toLong()

        override fun getView(position: Int, recycled: View?, parent: ViewGroup): View {
            val item = recycled ?: layoutInflater.inflate(R.layout.item_game, parent, false)
            val game = shown[position]
            item.findViewById<TextView>(R.id.name).text = game.name
            item.contentDescription = game.name
            images.cover(item.findViewById(R.id.art), game)
            return item
        }
    }

    private fun refresh() {
        // With a saved list on screen the update happens quietly.
        status(if (games.isEmpty()) getString(R.string.library_loading) else null)
        view<View>(R.id.refresh).isEnabled = false
        val app = applicationContext
        worker.execute {
            val result = runCatching { Library.fetch(app, session) }
            runOnUiThread {
                view<View>(R.id.refresh).isEnabled = true
                result.onSuccess {
                    show(it)
                    status(if (it.isEmpty()) getString(R.string.library_empty) else null)
                }.onFailure { status(getString(describe(it))) }
            }
        }
    }

    private fun show(list: List<Game>) {
        if (list == games) return
        games = list
        filter()
    }

    private fun filter() {
        val query = view<EditText>(R.id.search).text.toString().trim()
        val matching = if (query.isEmpty()) games else games.filter { it.name.contains(query, ignoreCase = true) }
        shown = when (sort) {
            Sort.RECENT -> matching.sortedWith(compareByDescending<Game> { it.lastPlayed }.thenBy(String.CASE_INSENSITIVE_ORDER) { it.name })
            Sort.NAME -> matching.sortedWith(compareBy(String.CASE_INSENSITIVE_ORDER) { it.name })
            Sort.TIME -> matching.sortedByDescending { it.minutes }
        }
        view<Button>(R.id.sort).setText(sort.label)
        view<TextView>(R.id.count).text = if (games.isEmpty()) "" else shown.size.toString()
        val last = games.maxByOrNull { it.lastPlayed }?.takeIf { it.lastPlayed > 0 && query.isEmpty() }
        visible(R.id.resume, last != null)
        if (last != null) {
            view<TextView>(R.id.resume_name).text = last.name
            view<TextView>(R.id.resume_info).text = info(last)
            images.header(view(R.id.resume_art), last)
        }
        gamesAdapter.notifyDataSetChanged()
    }

    private fun openGame(game: Game) {
        opened = game
        view<TextView>(R.id.game_name).text = game.name
        view<TextView>(R.id.game_time).text = if (game.minutes < 60) {
            getString(R.string.minutes_short, game.minutes)
        } else {
            getString(R.string.hours_short, game.minutes / 60)
        }
        view<TextView>(R.id.game_last).text = if (game.lastPlayed > 0) date(game.lastPlayed) else getString(R.string.never)
        images.header(view<ImageView>(R.id.game_art), game)
        select(R.id.tab_library)
        showDownload()
        view<View>(R.id.game_action).requestFocus()
    }

    private fun setUpDownloads() {
        view<View>(R.id.game_action).setOnClickListener {
            val game = opened ?: return@setOnClickListener
            val download = Downloads.current
            if (download?.appId != game.appId && Games.installed(this, game.appId)) {
                play(game)
            } else if (download?.appId == game.appId && download.running) DownloadService.pause(this) else askToDownload(game)
        }
        view<View>(R.id.game_options).setOnClickListener {
            val game = opened ?: return@setOnClickListener
            showLaunchOptions(game.appId, game.name) {
                Games.recheck(this, game.appId)
                askToDownload(game)
                showDownload()
            }
        }
        view<View>(R.id.steam_open).setOnClickListener {
            if (canPlay()) {
                makeRoom()
                GameActivity.openSteam(this)
            } else toast(Phone.verdict)
        }
        view<View>(R.id.game_delete).setOnClickListener {
            val game = opened ?: return@setOnClickListener
            AlertDialog.Builder(this)
                .setMessage(getString(R.string.delete_game_question, game.name))
                .setPositiveButton(R.string.delete_game) { _, _ -> delete(game) }
                .setNegativeButton(android.R.string.cancel, null)
                .show()
        }
    }

    private fun canPlay() = Build.VERSION.SDK_INT >= Build.VERSION_CODES.R && "arm64-v8a" in Build.SUPPORTED_ABIS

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
        if (!canPlay()) {
            toast(Phone.verdict)
            return
        }
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
            requestPermissions(arrayOf(android.Manifest.permission.POST_NOTIFICATIONS), 0)
        }
        // Looks through the game's folders, which takes a moment for a large one.
        Thread {
            val guard = AntiCheat.found(applicationContext, game.appId)
            runOnUiThread {
                if (isFinishing || isDestroyed) return@runOnUiThread
                if (guard == null) start(game) else warn(game, guard)
            }
        }.start()
    }

    private fun warn(game: Game, guard: String) {
        AlertDialog.Builder(this)
            .setTitle(guard)
            .setMessage(getString(R.string.anti_cheat_warning, game.name, guard))
            .setPositiveButton(R.string.play_anyway) { _, _ -> start(game) }
            .setNegativeButton(android.R.string.cancel, null)
            .show()
    }

    private fun start(game: Game) {
        makeRoom()
        GameActivity.play(this, game.appId, game.name)
    }

    private fun toast(text: Int) = Toast.makeText(this, text, Toast.LENGTH_LONG).show()

    private fun setUpWindowsTest() {
        view<View>(R.id.windows_test).setOnClickListener { WindowsTest.start(this) }
        view<View>(R.id.windows_copy).setOnClickListener {
            getSystemService(ClipboardManager::class.java)
                .setPrimaryClip(ClipData.newPlainText(getString(R.string.windows_test), WindowsTest.report))
        }
    }

    private fun showWindowsTest() {
        val supported = canPlay()
        view<Button>(R.id.windows_test).apply {
            isEnabled = supported && !WindowsTest.running
            alpha = if (isEnabled) 1f else 0.45f
        }
        val report = view<TextView>(R.id.windows_report)
        report.text = WindowsTest.report
        // The first run is long, and the screen going off would freeze it half way.
        report.keepScreenOn = WindowsTest.running
        visible(R.id.windows_report, WindowsTest.report.isNotEmpty())
        visible(R.id.windows_copy, WindowsTest.report.isNotEmpty() && !WindowsTest.running)
    }

    private fun askToDownload(game: Game) {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
            // Only for the progress notification; the download works without it.
            requestPermissions(arrayOf(android.Manifest.permission.POST_NOTIFICATIONS), 0)
        }
        if (!getSystemService(ConnectivityManager::class.java).isActiveNetworkMetered) {
            DownloadService.start(this, game.appId, game.name)
            return
        }
        AlertDialog.Builder(this)
            .setMessage(R.string.metered_question)
            .setPositiveButton(R.string.download) { _, _ -> DownloadService.start(this, game.appId, game.name) }
            .setNegativeButton(android.R.string.cancel, null)
            .show()
    }

    private fun delete(game: Game) {
        view<View>(R.id.game_delete).isEnabled = false
        view<View>(R.id.game_action).isEnabled = false
        val app = applicationContext
        worker.execute {
            Games.delete(app, game.appId)
            runOnUiThread {
                view<View>(R.id.game_delete).isEnabled = true
                if (Downloads.current?.appId == game.appId) Downloads.publish(null) else showDownload()
            }
        }
    }

    private fun showDownload() {
        val game = opened ?: return
        val download = Downloads.current
        val mine = download?.takeIf { it.appId == game.appId }
        val other = download?.takeIf { it.appId != game.appId && it.running }
        val installed = mine == null && Games.installed(this, game.appId)
        val partial = !installed && Games.partial(this, game.appId)
        view<Button>(R.id.game_action).apply {
            setText(
                when {
                    installed -> R.string.play
                    mine?.running == true -> R.string.pause
                    partial -> R.string.resume
                    else -> R.string.download
                },
            )
            isEnabled = installed || other == null
            alpha = if (isEnabled) 1f else 0.45f
        }
        view<ProgressBar>(R.id.game_progress).apply {
            visibility = if (mine != null && mine.total > 0) View.VISIBLE else View.GONE
            if (mine != null && mine.total > 0) progress = (mine.done * 1000 / mine.total).toInt()
        }
        view<TextView>(R.id.game_status).text = when {
            other != null && !installed -> getString(R.string.download_busy, other.name)
            mine?.error == R.string.error_space -> getString(R.string.error_space, size(mine.missingSpace))
            mine?.error != null -> getString(mine.error)
            mine != null && mine.total > 0 -> {
                val text = getString(R.string.download_progress, size(mine.done), size(mine.total))
                if (mine.running) text else "${getString(R.string.download_paused)} · $text"
            }
            mine?.running == true -> getString(R.string.download_preparing)
            installed -> getString(R.string.download_done)
            partial -> getString(R.string.download_paused)
            else -> ""
        }
        visible(R.id.game_delete, (installed || partial) && mine?.running != true)
        visible(R.id.game_options, installed)
    }

    private fun size(bytes: Long) = Formatter.formatShortFileSize(this, bytes)

    private fun closeGame() {
        opened = null
        select(R.id.tab_library)
    }

    private fun openGamePage(base: String) {
        val game = opened ?: return
        mark(R.id.tab_steam)
        visible(R.id.game_page, false)
        openWeb(R.id.tab_steam, base + game.appId)
    }

    private fun info(game: Game): String {
        val played = if (game.minutes < 60) {
            getString(R.string.played_minutes, game.minutes)
        } else {
            getString(R.string.played_hours, game.minutes / 60)
        }
        if (game.lastPlayed <= 0) return played
        return "$played · ${getString(R.string.last_played, date(game.lastPlayed))}"
    }

    private val dates by lazy { DateFormat.getDateInstance(DateFormat.MEDIUM, Locale.US) }

    private fun date(seconds: Long) = dates.format(Date(seconds * 1000))

    private fun setUpAccount() {
        view<TextView>(R.id.account_name_label).text = session.account
        view<TextView>(R.id.avatar).text = session.account.take(1).uppercase()
        view<TextView>(R.id.version).text = packageManager.getPackageInfo(packageName, 0).versionName
        view<View>(R.id.sign_out).setOnClickListener {
            AlertDialog.Builder(this)
                .setMessage(R.string.sign_out_question)
                .setPositiveButton(R.string.sign_out) { _, _ -> signOut() }
                .setNegativeButton(android.R.string.cancel, null)
                .show()
        }
    }

    private fun signOut() {
        DownloadService.pause(this)
        Downloads.publish(null)
        hideWeb()
        dropPages(keep = null)
        SteamWeb.clear()
        WebSession.clear()
        Library.clear(this)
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

    private fun status(text: String?) {
        val target = view<TextView>(R.id.library_status)
        target.visibility = if (text == null) View.GONE else View.VISIBLE
        target.text = text
    }

    private fun visible(id: Int, on: Boolean) {
        view<View>(id).visibility = if (on) View.VISIBLE else View.GONE
    }

    private fun <T : View> view(id: Int): T = findViewById(id)

    private companion object {
        const val STORE = "https://store.steampowered.com"
        const val COMMUNITY = "https://steamcommunity.com"
    }
}
