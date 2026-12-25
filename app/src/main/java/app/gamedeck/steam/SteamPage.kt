package app.gamedeck.steam

import android.app.Activity
import android.net.Uri
import android.view.View
import android.view.ViewGroup
import android.widget.ArrayAdapter
import android.widget.FrameLayout
import android.widget.LinearLayout
import android.widget.ListPopupWindow
import android.widget.TextView
import app.gamedeck.Game
import app.gamedeck.Images
import app.gamedeck.Look
import app.gamedeck.Profile
import app.gamedeck.R
import app.gamedeck.Session
import app.gamedeck.SteamException
import app.gamedeck.px
import java.net.ConnectException
import java.net.SocketTimeoutException
import java.net.UnknownHostException
import java.util.concurrent.ExecutorService

/**
 * Steam as an app of its own inside this one: its bar, its tabs, and in each tab the screens opened
 * from one another. With Steam's original look asked for, it is the website and nothing else.
 */
class SteamPage(
    val activity: Activity,
    val session: Session,
    val images: Images,
    private val worker: ExecutorService,
    val owned: (Int) -> Game?,
    val openGame: (Game) -> Unit,
    /** A screen that another tab of the app asked for has been left. */
    private val leave: (Int) -> Unit,
) {
    private val original = Look.steamOriginal(activity)
    val api = StoreApi(activity.applicationContext, session)

    /** Test builds only: a chat that answers in Steam's place, and pages opened with no account. */
    val chat: Talks = stand?.invoke() ?: Chat(activity.applicationContext, session)
    val signedOut = stand != null

    /** Counts what was added to the wishlist or taken off it, so that the list knows to read anew. */
    var wishes = 0

    private val stacks = List(4) { mutableListOf<Screen>() }
    private var tab = STORE_TAB
    private var visible = false

    /** The screen that was told it is on view. */
    private var onView: Screen? = null

    private val root: View = view(R.id.steam_page)
    private val frame: FrameLayout = view(R.id.steam_frame)
    private val bar: LinearLayout = view(R.id.steam_bar)
    private val tabs: LinearLayout = view(R.id.steam_tabs)
    private val segments = listOf(R.id.steam_tab_store, R.id.steam_tab_wishlist, R.id.steam_tab_community, R.id.steam_tab_chat)
        .map { view<TextView>(it) }

    init {
        segments.forEachIndexed { index, segment -> segment.setOnClickListener { select(index) } }
        view<View>(R.id.steam_back).setOnClickListener { back() }
        view<View>(R.id.steam_search).setOnClickListener { search() }
        view<View>(R.id.steam_cart).setOnClickListener { site("$STORE/cart/", activity.getString(R.string.steam_cart)) }
        view<View>(R.id.steam_more).setOnClickListener(::more)
        chat.changed = {
            when (val top = onView) {
                is Friends -> top.changed()
                is Talk -> top.changed()
            }
            badge()
        }
    }

    private fun <T : View> view(id: Int): T = activity.findViewById(id)

    private val stack get() = stacks[tab]

    private fun start(index: Int): Screen = when {
        original -> WebScreen(this, "$STORE/", null)
        index == WISHLIST -> Wishlist(this)
        index == COMMUNITY_TAB -> WebScreen(this, "$COMMUNITY/", null)
        index == CHAT -> Friends(this)
        else -> StoreHome(this)
    }

    fun show() {
        visible = true
        root.visibility = View.VISIBLE
        if (stack.isEmpty()) stack.add(start(tab))
        render()
    }

    fun hide() {
        visible = false
        root.visibility = View.GONE
        onView?.hidden()
        onView = null
    }

    /** The app is out of sight, or a game is about to start: nothing keeps running for Steam. */
    fun pause() {
        onView?.hidden()
        onView = null
        chat.close()
    }

    fun resume() {
        if (visible) render()
    }

    private fun render() {
        val top = stack.last()
        if (onView !== top) {
            onView?.hidden()
            onView = null
        }
        if (frame.getChildAt(0) !== top.view) {
            frame.removeAllViews()
            frame.addView(top.view, -1, -1)
        }
        chrome()
        if (onView == null) {
            onView = top
            top.shown()
        }
        badge()
    }

    private fun chrome() {
        val top = stack.last()
        val deeper = stack.size > 1 || top.cameFrom != 0
        val searching = top is Search
        bar.visibility = if (original) View.GONE else View.VISIBLE
        view<View>(R.id.steam_back).visibility = if (deeper) View.VISIBLE else View.GONE
        view<View>(R.id.steam_query).visibility = if (searching) View.VISIBLE else View.GONE
        view<View>(R.id.steam_search).visibility = if (searching) View.GONE else View.VISIBLE
        // Sideways there is no height for two rows: at the start of a tab the tabs take the title's place.
        val across = activity.resources.configuration.orientation == android.content.res.Configuration.ORIENTATION_LANDSCAPE
        val inBar = across && !deeper && !searching
        val home: ViewGroup = if (inBar) bar else root as ViewGroup
        if (tabs.parent !== home) {
            (tabs.parent as ViewGroup).removeView(tabs)
            if (inBar) bar.addView(tabs, 1, LinearLayout.LayoutParams(0, -1, 1f))
            else home.addView(tabs, 1, LinearLayout.LayoutParams(-1, tabs.px(40)))
        }
        tabs.visibility = if (original || across && !inBar) View.GONE else View.VISIBLE
        view<TextView>(R.id.steam_title).apply {
            text = top.title ?: activity.getString(TITLES[tab])
            visibility = if (searching || inBar) View.GONE else View.VISIBLE
        }
        segments.forEachIndexed { index, segment -> segment.isSelected = index == tab }
    }

    private fun badge() {
        val count = chat.unread()
        val name = activity.getString(R.string.steam_chat)
        segments[CHAT].text = if (count > 0) "$name · $count" else name
    }

    /** A screen whose name arrived after it was opened. */
    fun retitled(screen: Screen) {
        if (onView === screen) chrome()
    }

    fun select(index: Int) {
        if (original) return
        if (index == tab && visible) {
            if (stack.size > 1) {
                while (stack.size > 1) stack.removeAt(stack.lastIndex).also { it.hidden() }.destroy()
                render()
            } else {
                stack.last().top()
            }
            return
        }
        tab = index
        if (stack.isEmpty()) stack.add(start(index))
        render()
    }

    /** The button of the whole app, pressed while Steam is already on view. */
    fun again() {
        if (original) (stack.last() as WebScreen).go("$STORE/") else select(tab)
    }

    private fun push(screen: Screen) {
        stack.add(screen)
        render()
    }

    /** False when there is nowhere left to go back to inside Steam. */
    fun back(): Boolean {
        val top = stack.lastOrNull() ?: return false
        if (top.back()) return true
        val from = top.cameFrom
        if (stack.size > 1) {
            stack.removeAt(stack.lastIndex)
            top.hidden()
            if (onView === top) onView = null
            top.destroy()
            if (from == 0) render()
        } else if (from == 0) {
            return false
        }
        if (from != 0) {
            top.cameFrom = 0
            leave(from)
        }
        return true
    }

    private fun search() {
        if (tab != STORE_TAB) {
            tab = STORE_TAB
            if (stack.isEmpty()) stack.add(start(tab))
        }
        val open = stack.indexOfLast { it is Search }
        if (open < 0) return push(Search(this))
        while (stack.lastIndex > open) stack.removeAt(stack.lastIndex).destroy()
        render()
    }

    fun product(appId: Int, from: Int = 0) {
        if (original) return site("$STORE/app/$appId/", from = from)
        push(ProductPage(this, appId).also { it.cameFrom = from })
    }

    fun talk(friend: Friend) = push(Talk(this, friend))

    /** One of Steam's web pages, on top of the screen it was asked from. */
    fun site(address: String, title: String? = null, from: Int = 0) {
        if (stack.isEmpty()) stack.add(start(tab))
        val top = stack.last()
        if (original) {
            (top as WebScreen).cameFrom = from
            top.go(address)
            return render()
        }
        push(WebScreen(this, address, title ?: "Steam").also { it.cameFrom = from })
    }

    /** [address] asked for by another tab of the app, [from]; back returns there. */
    fun open(address: String, from: Int) {
        visible = true
        root.visibility = View.VISIBLE
        val app = appOf(Uri.parse(address))
        if (app != null) {
            tab = STORE_TAB
            if (stack.isEmpty()) stack.add(start(tab))
            product(app, from)
        } else {
            if (address.startsWith(COMMUNITY)) tab = COMMUNITY_TAB
            site(address, from = from)
        }
    }

    /** What the website's header offered and no tab does. */
    private fun more(anchor: View) {
        val items = listOf(
            R.string.steam_notifications to "$COMMUNITY/my/notifications",
            R.string.steam_inventory to "$COMMUNITY/my/inventory/",
            R.string.steam_market to "$COMMUNITY/market/",
            R.string.steam_profile to Profile.address(session.steamId),
            R.string.steam_account to "$STORE/account/",
        )
        val popup = ListPopupWindow(activity)
        popup.anchorView = anchor
        popup.width = anchor.px(240)
        popup.verticalOffset = anchor.px(4)
        popup.isModal = true
        popup.setBackgroundDrawable(activity.getDrawable(R.drawable.bg_dropdown))
        popup.setAdapter(object : ArrayAdapter<String>(activity, R.layout.dropdown_line, items.map { activity.getString(it.first) }) {
            override fun getView(position: Int, recycled: View?, parent: ViewGroup) =
                (super.getView(position, recycled, parent) as TextView).apply { setCompoundDrawables(null, null, null, null) }
        })
        popup.setOnItemClickListener { _, _, position, _ ->
            popup.dismiss()
            site(items[position].second, activity.getString(items[position].first))
        }
        popup.show()
    }

    /** Runs [work] away from the main thread, and [done] on it if the screen is still there. */
    fun <T> ask(work: () -> T, done: (Result<T>) -> Unit) {
        if (worker.isShutdown) return
        worker.execute {
            val result = runCatching(work)
            activity.runOnUiThread { if (!activity.isDestroyed) done(result) }
        }
    }

    fun describe(error: Throwable): Int = when (error) {
        is SteamException -> R.string.error_web_session
        is UnknownHostException, is SocketTimeoutException, is ConnectException -> R.string.error_network
        else -> R.string.error_steam
    }

    /** The phone turned. */
    fun arrange() {
        if (visible && stack.isNotEmpty()) chrome()
    }

    /** Web pages cost far more memory than the rest, so those out of sight give theirs up. */
    fun trim() = stacks.forEach { screens -> screens.filter { it !== onView }.forEach { it.destroy() } }

    /** Everything goes: a game takes the memory, or the app is closing. */
    fun drop() {
        pause()
        stacks.forEach { screens -> screens.forEach { it.destroy() } }
    }

    companion object {
        const val STORE = "https://store.steampowered.com"
        const val COMMUNITY = "https://steamcommunity.com"
        const val STORE_TAB = 0
        const val WISHLIST = 1
        const val COMMUNITY_TAB = 2
        const val CHAT = 3
        private val TITLES = listOf(R.string.steam_store, R.string.steam_wishlist, R.string.steam_community, R.string.steam_chat)

        /** Test builds set this; see [chat]. */
        var stand: (() -> Talks)? = null

        /** The game whose store page [address] is, if it is one. */
        fun appOf(address: Uri): Int? {
            if (address.host != "store.steampowered.com") return null
            val path = address.pathSegments
            return if (path.getOrNull(0) == "app") path.getOrNull(1)?.toIntOrNull() else null
        }
    }
}
