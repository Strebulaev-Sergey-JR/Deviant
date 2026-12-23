package app.gamedeck

import android.app.Activity
import android.app.AlertDialog
import android.content.ComponentCallbacks2
import android.content.Intent
import android.content.res.Configuration
import android.os.Build
import android.os.Bundle
import android.text.Editable
import android.text.TextWatcher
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
import android.widget.TextView
import android.window.OnBackInvokedDispatcher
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

    private val tabs = listOf(R.id.tab_library, R.id.tab_steam, R.id.tab_account)
    private val worker = Executors.newFixedThreadPool(3)
    private lateinit var session: Session
    private lateinit var images: Images
    /** One page per tab, kept so that switching back is instant. [web] is the one on screen. */
    private val pages = mutableMapOf<Int, WebView>()
    private val loading = mutableSetOf<WebView>()
    private var web: WebView? = null
    private var tab = R.id.tab_library

    /** Which part of Steam the Steam tab shows: store, community or chat. */
    private val parts = listOf(R.id.part_store, R.id.part_community, R.id.part_chat)
    private var part = R.id.part_store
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
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
            onBackInvokedDispatcher.registerOnBackInvokedCallback(OnBackInvokedDispatcher.PRIORITY_DEFAULT) { back() }
        }

        show(Library.cached(this, session.steamId))
        parts.forEach { id -> view<View>(id).setOnClickListener { openPart(id) } }
        select(R.id.tab_library)
        refresh()
        SignIn.renewIfDue(this)
        // The store is the slowest page, so it starts loading before it is asked for.
        view<View>(R.id.web_frame).postDelayed({ if (!isDestroyed) prepare(R.id.part_store, "$STORE/") }, 1500)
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
        visible(R.id.account_page, id == R.id.tab_account)
        // Tapping the open tab again goes back to its first page.
        if (id == R.id.tab_steam) openPart(part, restart = again) else hideWeb()
    }

    private fun mark(id: Int) {
        tab = id
        tabs.forEach { view<View>(it).isSelected = it == id }
    }

    private fun openPart(id: Int, restart: Boolean = part == id) {
        part = id
        parts.forEach { view<View>(it).isSelected = it == id }
        visible(R.id.switcher, true)
        val home = when (id) {
            R.id.part_store -> "$STORE/"
            R.id.part_community -> "$COMMUNITY/"
            else -> "$COMMUNITY/chat/"
        }
        if (restart || pages[id] == null) openWeb(id, home) else showPage(pages.getValue(id))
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
        view<Button>(R.id.game_back).setOnClickListener { closeGame() }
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
            val owned = result.getOrNull() ?: return@execute
            val drawn = runCatching { Library.withArt(app, session, owned) }.getOrNull() ?: return@execute
            if (drawn != owned) runOnUiThread { show(drawn) }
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
            Sort.RECENT -> matching.sortedWith(compareByDescending<Game> { it.lastPlayed }.thenBy { it.name.lowercase() })
            Sort.NAME -> matching.sortedBy { it.name.lowercase() }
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
        view<TextView>(R.id.game_info).text = info(game)
        images.header(view<ImageView>(R.id.game_art), game)
        select(R.id.tab_library)
        view<View>(R.id.game_store).requestFocus()
    }

    private fun closeGame() {
        opened = null
        select(R.id.tab_library)
    }

    private fun openGamePage(base: String) {
        val game = opened ?: return
        mark(R.id.tab_steam)
        part = R.id.part_store
        parts.forEach { view<View>(it).isSelected = it == part }
        visible(R.id.switcher, true)
        visible(R.id.game_page, false)
        openWeb(part, base + game.appId)
    }

    private fun info(game: Game): String {
        val played = if (game.minutes < 60) {
            getString(R.string.played_minutes, game.minutes)
        } else {
            getString(R.string.played_hours, game.minutes / 60)
        }
        if (game.lastPlayed <= 0) return played
        val date = DateFormat.getDateInstance(DateFormat.MEDIUM, Locale.US).format(Date(game.lastPlayed * 1000))
        return "$played · ${getString(R.string.last_played, date)}"
    }

    private fun setUpAccount() {
        view<TextView>(R.id.account_name_label).text = session.account
        val links = mapOf(
            R.id.open_profile to "$COMMUNITY/profiles/${session.steamId}/",
            R.id.open_wishlist to "$STORE/wishlist/profiles/${session.steamId}/",
            R.id.open_cart to "$STORE/cart/",
            R.id.open_inventory to "$COMMUNITY/profiles/${session.steamId}/inventory/",
            R.id.open_market to "$COMMUNITY/market/",
            R.id.open_friends to "$COMMUNITY/profiles/${session.steamId}/friends/",
            R.id.open_notifications to "$COMMUNITY/profiles/${session.steamId}/notifications/",
            R.id.open_settings to "$STORE/account/",
        )
        for ((id, address) in links) {
            view<Button>(id).setOnClickListener {
                visible(R.id.account_page, false)
                visible(R.id.switcher, false)
                openWeb(R.id.tab_account, address)
            }
        }
        view<Button>(R.id.sign_out).setOnClickListener {
            AlertDialog.Builder(this)
                .setMessage(R.string.sign_out_question)
                .setPositiveButton(R.string.sign_out) { _, _ -> signOut() }
                .setNegativeButton(android.R.string.cancel, null)
                .show()
        }
    }

    private fun signOut() {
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
