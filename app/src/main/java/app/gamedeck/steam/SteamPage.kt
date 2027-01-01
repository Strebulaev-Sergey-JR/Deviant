package app.gamedeck.steam

import android.app.Activity
import android.content.Context
import android.graphics.drawable.InsetDrawable
import android.net.Uri
import android.os.Bundle
import android.text.TextPaint
import android.util.TypedValue
import android.view.Gravity
import android.view.View
import android.widget.FrameLayout
import android.widget.LinearLayout
import android.widget.TextView
import app.gamedeck.Game
import app.gamedeck.Games
import app.gamedeck.Images
import app.gamedeck.Look
import app.gamedeck.Profile
import app.gamedeck.R
import app.gamedeck.Session
import app.gamedeck.SteamException
import app.gamedeck.WebAsks
import app.gamedeck.ask
import app.gamedeck.px
import app.gamedeck.refused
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
    val play: (Game) -> Unit,
    val download: (Game) -> Unit,
    /** A screen that another tab of the app asked for has been left. */
    private val leave: (Int) -> Unit,
    /** Answers Steam's pages when they want a file or the microphone. */
    val asks: WebAsks,
    /** Starts an installed game so that it joins a friend's. */
    private val joinGame: (Game, String) -> Unit,
    /** Something may have been paid for: the library is to be read anew. */
    private val bought: () -> Unit,
) {
    private val original = Look.steamOriginal(activity)
    val api = StoreApi(activity.applicationContext, session)

    /** Test builds only: a chat that answers in Steam's place, and pages opened with no account. */
    val chat: Talks = stand?.invoke() ?: Chat.of(activity, session)
    val signedOut = stand != null

    /** Counts what was added to the wishlist or taken off it, so that the list knows to read anew. */
    var wishes = 0

    /** What is in the cart, as far as Steam has said. */
    var cart: List<Int> = emptyList()
        set(value) {
            field = value
            view<TextView>(R.id.steam_cart_count).apply {
                text = value.size.toString()
                visibility = if (value.isEmpty()) View.GONE else View.VISIBLE
            }
        }

    private val stacks = List(3) { mutableListOf<Screen>() }
    private var tab = STORE_TAB
    private var visible = false

    /** Steam's chat page, built when it is first asked for. */
    private var voice: VoiceScreen? = null

    /** Whether a talk by voice goes on. */
    val talking get() = voice?.busy == true

    /** The screen that was told it is on view. */
    private var onView: Screen? = null

    private val root: View = view(R.id.steam_page)
    private val frame: FrameLayout = view(R.id.steam_frame)
    private val bar: LinearLayout = view(R.id.steam_bar)
    private val tabs: LinearLayout = view(R.id.steam_tabs)
    private val segments = listOf(R.id.steam_tab_store, R.id.steam_tab_community, R.id.steam_tab_chat)
        .map { view<TextView>(it) }

    init {
        segments.forEachIndexed { index, segment -> segment.setOnClickListener { select(index) } }
        // 48 dp to touch, with the circle that is seen drawn 4 dp inside.
        for (id in listOf(R.id.steam_back, R.id.steam_call, R.id.steam_search, R.id.steam_cart, R.id.steam_more)) {
            view<View>(id).run {
                background = InsetDrawable(background, px(4))
                // The new background brings padding of its own.
                setPadding(px(14), px(14), px(14), px(14))
            }
        }
        view<View>(R.id.steam_back).setOnClickListener { back() }
        view<View>(R.id.steam_search).setOnClickListener { search() }
        view<View>(R.id.steam_cart).setOnClickListener { cartPage() }
        view<View>(R.id.steam_more).setOnClickListener {
            // Over a conversation the button is that conversation's own.
            val top = stacks[tab].lastOrNull()
            if (top is Talk) top.menu() else if (top !is Menu) push(Menu(this))
        }
        // A group's channel is talked in from the web chat's own list.
        view<View>(R.id.steam_call).setOnClickListener {
            (stack.last() as? Talk)?.let {
                // A group's name comes before that of the channel.
                if (it.peer.group) chatPage(group = it.title.substringBefore(" · ")) else call(it.peer.id, it.title)
            }
        }
        // The friend's name leads to their profile.
        view<View>(R.id.steam_who).setOnClickListener {
            (stack.lastOrNull() as? Talk)?.takeUnless { it.peer.group }?.let { site(Profile.address(it.peer.id.toString()), it.title) }
        }
        // The phone was turned or its window resized: the tabs may now need a row of their own, or no longer.
        bar.addOnLayoutChangeListener { view, left, _, right, _, oldLeft, _, oldRight, _ ->
            if (right - left != oldRight - oldLeft && stack.isNotEmpty()) view.post(::chrome)
        }
        tabs.addOnLayoutChangeListener { view, left, _, right, _, oldLeft, _, oldRight, _ ->
            if (right - left != oldRight - oldLeft) view.post(::fitTabs)
        }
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
        index == COMMUNITY_TAB -> CommunityHome(this)
        index == CHAT -> Friends(this)
        else -> StoreHome(this)
    }

    fun show() {
        visible = true
        root.visibility = View.VISIBLE
        if (stack.isEmpty()) stack.add(start(tab))
        render()
        countCart()
    }

    fun hide() {
        visible = false
        root.visibility = View.GONE
        leaving()
        onView = null
    }

    /** The screen on view goes out of sight: one that money was paid on may have changed things. */
    private fun leaving() {
        if (paying && onView is WebScreen) {
            countCart()
            bought()
        }
        onView?.hidden()
    }

    /** The app is out of sight, or a game is about to start: nothing keeps running for Steam. */
    fun pause() {
        onView?.hidden()
        onView = null
        chat.close()
    }

    fun resume() {
        if (visible) render()
        // Back from the bank's own app, perhaps.
        if (paying) {
            countCart()
            bought()
        }
        // Connected from the start, so that what is unread shows on the app's own tab.
        if (!original) {
            chat.start()
            if (!signedOut) ChatWatch.start(activity)
        }
    }

    private fun render() {
        val top = stack.last()
        if (onView !== top) {
            leaving()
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

    /** One row: the tabs where a tab starts, and deeper the way back and where one is. */
    private fun chrome() {
        val top = stack.last()
        // A page that was followed somewhere from where a tab starts has a way back too.
        val deeper = stack.size > 1 || top.cameFrom != 0 || (top as? WebScreen)?.inside == true
        val searching = top is Search
        bar.visibility = if (original) View.GONE else View.VISIBLE
        view<View>(R.id.steam_back).visibility = if (deeper) View.VISIBLE else View.GONE
        view<View>(R.id.steam_query).visibility = if (searching) View.VISIBLE else View.GONE
        // A conversation has the call in the place of what belongs to the store.
        val conversation = top is Talk
        val shop = !conversation && (tab == STORE_TAB || top is ProductPage)
        view<View>(R.id.steam_search).visibility = if (searching || !shop) View.GONE else View.VISIBLE
        view<View>(R.id.steam_cart_box).visibility = if (shop) View.VISIBLE else View.GONE
        view<View>(R.id.steam_call).visibility = if (conversation) View.VISIBLE else View.GONE
        // Its own list is what the button would open.
        view<View>(R.id.steam_more).visibility = if (top is Menu) View.GONE else View.VISIBLE
        // On a narrow screen the tabs have a row of their own, under the name and the buttons.
        val under = !original && activity.resources.configuration.screenWidthDp < ONE_ROW_WIDTH
        placeTabs(under)
        tabs.visibility = if (deeper || searching) View.GONE else View.VISIBLE
        view<TextView>(R.id.steam_title).apply {
            val name = under && !deeper
            text = if (name) "Steam" else top.title ?: activity.getString(TITLES[tab])
            setPaddingRelative(if (name) dp(8) else 0, 0, 0, 0)
            visibility = if ((deeper || under) && !searching && !conversation) View.VISIBLE else View.GONE
        }
        view<FrameLayout>(R.id.steam_who).apply {
            val header = (top as? Talk)?.header
            if (getChildAt(0) !== header) {
                removeAllViews()
                header?.let { addView(it, FrameLayout.LayoutParams(-1, -2, Gravity.CENTER_VERTICAL)) }
            }
            visibility = if (header == null) View.GONE else View.VISIBLE
            isClickable = top is Talk && !top.peer.group
            isFocusable = isClickable
            setBackgroundResource(if (isClickable) R.drawable.bg_row else 0)
        }
        segments.forEachIndexed { index, segment -> segment.isSelected = index == tab }
        notice()
    }

    /** Over the friends: why word of new messages may not arrive, and the way to put it right. */
    private fun notice() {
        val wanted = !original && !signedOut && tab == CHAT && stack.size == 1
        val trouble = if (wanted) ChatAlerts.trouble(activity) else null
        val card = view<View>(R.id.steam_notice)
        if (trouble == null) {
            card.visibility = View.GONE
            return
        }
        val blocked = trouble == ChatAlerts.Trouble.BLOCKED
        view<TextView>(R.id.steam_notice_words).setText(if (blocked) R.string.notify_blocked else R.string.notify_stopped)
        view<TextView>(R.id.steam_notice_fix).apply {
            setText(if (blocked) R.string.notify_open_settings else R.string.notify_allow_battery)
            setOnClickListener { ChatAlerts.fix(activity, trouble) }
        }
        view<View>(R.id.steam_notice_close).setOnClickListener {
            ChatAlerts.dismiss(activity, trouble)
            card.visibility = View.GONE
        }
        card.visibility = View.VISIBLE
    }

    /** Moves the tabs into the bar, beside its buttons, or to a row under it. */
    private fun placeTabs(under: Boolean) {
        val page = root as LinearLayout
        val wanted = if (under) page else bar
        val now = tabs.parent as LinearLayout
        if (now === wanted) return
        now.removeView(tabs)
        if (under) {
            val row = LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, dp(40))
            row.setMargins(dp(6), 0, dp(6), dp(4))
            page.addView(tabs, page.indexOfChild(bar) + 1, row)
        } else {
            bar.addView(tabs, 1, LinearLayout.LayoutParams(0, dp(40), 1f))
        }
    }

    private fun dp(value: Int) = (value * activity.resources.displayMetrics.density).toInt()

    /** The three tabs are written in one size: the largest at which the longest words still fit. */
    private fun fitTabs() {
        val room = tabs.width
        if (room == 0) return
        val metrics = activity.resources.displayMetrics
        val paint = TextPaint(segments[0].paint)
        var size = LARGEST_TAB
        while (size > SMALLEST_TAB) {
            paint.textSize = TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_SP, size.toFloat(), metrics)
            if (segments.sumOf { paint.measureText(it.text.toString()).toInt() + it.paddingStart + it.paddingEnd } <= room) break
            size--
        }
        segments.forEach { it.setTextSize(TypedValue.COMPLEX_UNIT_SP, size.toFloat()) }
    }

    private fun badge() {
        val count = chat.unread()
        fun counted(words: Int) = activity.getString(words).let { if (count > 0) "$it · $count" else it }
        segments[CHAT].text = counted(R.string.steam_chat)
        view<TextView>(R.id.tab_steam).run {
            foreground = if (count > 0) CountBadge(count, resources.displayMetrics.density) else null
            contentDescription = counted(R.string.tab_stores)
        }
        tabs.post(::fitTabs)
    }

    /** A screen whose name arrived after it was opened. */
    fun retitled(screen: Screen) {
        if (onView === screen) chrome()
    }

    fun select(index: Int) {
        if (original) return
        if (index == tab && visible) {
            if (stack.size > 1) {
                while (stack.size > 1) close(stack.removeAt(stack.lastIndex))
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
        if (!original) return select(tab)
        while (stack.size > 1) close(stack.removeAt(stack.lastIndex))
        render()
        (stack.last() as WebScreen).go("$STORE/")
    }

    private fun push(screen: Screen) {
        stack.add(screen)
        render()
    }

    /** False when there is nowhere left to go back to inside Steam. */
    fun back(): Boolean {
        val top = stack.lastOrNull() ?: return false
        return top.back() || leaveTop()
    }

    /** For a screen that could tell only later that it had nowhere of its own to go back to. */
    fun pop(screen: Screen) {
        if (stack.lastOrNull() === screen) leaveTop()
    }

    private fun leaveTop(): Boolean {
        val top = stack.lastOrNull() ?: return false
        val from = top.cameFrom
        if (stack.size > 1) {
            close(stack.removeAt(stack.lastIndex))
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

    private fun close(screen: Screen) {
        if (paying && screen is WebScreen) settle()
        screen.hidden()
        if (onView === screen) onView = null
        if (!screen.busy) screen.destroy()
    }

    /**
     * Steam's own chat, for what the screens here do not do: talking by voice, group chats, sending
     * pictures. With a [friend], their conversation in it, and a [call] to them if asked for; with a
     * [group]'s name, that group's.
     */
    fun chatPage(friend: Long = 0, call: Boolean = false, name: String? = null, group: String? = null) {
        val screen = voice ?: VoiceScreen(this).also { voice = it }
        if (friend != 0L) screen.friend(friend, call, name)
        if (group != null) screen.group(group)
        stacks.forEach { it.remove(screen) }
        if (!original) tab = CHAT
        if (stack.isEmpty()) stack.add(start(tab))
        push(screen)
    }

    /** Calls a friend, after asking: a touch by mistake would ring them. */
    fun call(friend: Long, name: String) = activity.ask(activity.getString(R.string.call_ask, name), R.string.steam_call) {
        chatPage(friend, call = true, name = name)
    }

    /** The page was given the microphone. */
    fun heard() {
        voice?.heard()
    }

    /** The page asked for the microphone and was not given it. */
    fun unheard() {
        voice?.refused()
    }

    /** The talk was ended from outside its screen, which goes with it. */
    fun voiceEnded() {
        val screen = voice ?: return
        stacks.forEach { it.remove(screen) }
        if (onView === screen) onView = null
        if (visible && stack.isNotEmpty()) render()
    }

    private fun search() {
        // On top of where it was asked from, so that back returns there.
        val open = stack.indexOfLast { it is Search }
        if (open < 0) return push(Search(this))
        while (stack.lastIndex > open) close(stack.removeAt(stack.lastIndex))
        render()
    }

    fun wishlist() = push(Wishlist(this))

    /** The store's games under [title], narrowed by [filter]. */
    fun browse(title: String, filter: Filter) = push(Browse(this, title, filter))

    fun cartPage() {
        // A cart that is open already is fetched anew, not covered by another.
        val open = stack.indexOfLast { (it as? WebScreen)?.atCart == true }
        if (open < 0) return site("$STORE/cart/", activity.getString(R.string.steam_cart))
        while (stack.lastIndex > open) close(stack.removeAt(stack.lastIndex))
        render()
        (stack[open] as WebScreen).go("$STORE/cart/")
    }

    /** From the cart on to more shopping: the store's own tab, where it starts. */
    fun shop() {
        if (original) return
        if (stack.size > 1 && stack.last() is WebScreen) close(stack.removeAt(stack.lastIndex))
        tab = STORE_TAB
        if (stack.isEmpty()) stack.add(start(tab))
        while (stack.size > 1) close(stack.removeAt(stack.lastIndex))
        render()
    }

    private fun countCart() {
        if (signedOut || original) return
        // A count that cannot be had leaves the one there is.
        ask({ api.cart() }) { result -> result.onSuccess { cart = it } }
    }

    /** Set from the first page of paying until the player is elsewhere. */
    private var paying = false

    /** A page of Steam has been shown: the cart may have changed on it. */
    fun visited(address: String?) {
        val at = address?.let(Uri::parse) ?: return
        val path = at.path.orEmpty()
        val store = at.host == "store.steampowered.com"
        if (at.host == "checkout.steampowered.com" || store && path.startsWith("/checkout")) {
            paying = true
            countCart()
        } else {
            if (paying) settle()
            if (store && path.startsWith("/cart")) countCart()
        }
    }

    private fun settle() {
        paying = false
        countCart()
        bought()
    }

    fun product(appId: Int, from: Int = 0) {
        if (original) return site("$STORE/app/$appId/", from = from)
        push(ProductPage(this, appId).also { it.cameFrom = from })
    }

    fun talk(peer: Peer, name: String) = push(Talk(this, peer, name))

    /**
     * A conversation asked for from outside Steam's screens. With its [name] known it opens at once,
     * without waiting for the list of friends.
     */
    fun openChat(peer: Peer, name: String) {
        if (original) return chatPage(if (peer.group) 0 else peer.id, group = name.takeIf { peer.group })
        tab = CHAT
        if (stack.isEmpty()) stack.add(start(tab))
        while (stack.size > 1) close(stack.removeAt(stack.lastIndex))
        render()
        val known = name.ifEmpty { if (peer.group) "" else chat.friend(peer.id)?.name.orEmpty() }
        if (known.isNotEmpty()) return talk(peer, known)
        chat.friends { result ->
            val found = result.getOrNull()?.friends?.firstOrNull { it.id == peer.id }
            if (found != null && tab == CHAT && stack.size == 1 && !activity.isDestroyed) talk(peer, found.name)
        }
    }

    /** Into a friend's game: it starts if it is on the phone, and its page is opened to fetch it otherwise. */
    fun join(appId: Int, connect: String) {
        val game = owned(appId)
        when {
            game == null -> product(appId)
            !Games.installed(activity, appId) -> openGame(game)
            else -> joinGame(game, connect)
        }
    }

    /** One of Steam's web pages, on top of the screen it was asked from. */
    fun site(address: String, title: String? = null, from: Int = 0) {
        if (stack.isEmpty()) stack.add(start(tab))
        val top = stack.last()
        if (original) {
            (top as WebScreen).cameFrom = from
            top.go(address)
            return render()
        }
        // A game's own pages are named after it, where the app knows it; others after what they say.
        val name = title ?: Uri.parse(address).pathSegments.let { path ->
            path.getOrNull(1)?.toIntOrNull()?.takeIf { path[0] == "app" }?.let(owned)?.name
        }
        push(WebScreen(this, address, name, learns = name == null).also { it.cameFrom = from })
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

    /** Runs [work] away from the main thread, and [done] on it if the screen is still there. */
    fun <T> ask(work: () -> T, done: (Result<T>) -> Unit) {
        if (worker.isShutdown) return
        worker.execute {
            val result = runCatching(work)
            activity.runOnUiThread { if (!activity.isDestroyed) done(result) }
        }
    }

    fun describe(error: Throwable): Int = steamError(error)

    /** Where the player is, for the app to come back to after it was closed to make room for a game. */
    fun save() = Bundle().apply {
        putInt(TAB, tab)
        putBoolean(ORIGINAL, original)
        stacks.forEachIndexed { index, screens ->
            val kept = screens.mapIndexedNotNull { depth, screen ->
                screen.keep()?.apply {
                    putBoolean(BASE, depth == 0)
                    putInt(FROM, screen.cameFrom)
                }
            }
            putParcelableArrayList("$SCREENS$index", ArrayList(kept))
        }
    }

    fun restore(state: Bundle) {
        tab = state.getInt(TAB).coerceIn(stacks.indices)
        // The look may have been changed meanwhile: the same place then takes another kind of screen.
        val changed = state.getBoolean(ORIGINAL, original) != original
        stacks.forEachIndexed { index, screens ->
            if (screens.isNotEmpty()) return@forEachIndexed
            @Suppress("DEPRECATION")
            val kept = state.getParcelableArrayList<Bundle>("$SCREENS$index").orEmpty()
            for (one in kept) {
                // Steam's original look is the website alone, so a game's page is its address there.
                val address = one.getString(ADDRESS) ?: "$STORE/app/${one.getInt(APP)}/".takeIf { original }
                if (one.getBoolean(BASE)) {
                    screens.add(start(index).also { if (address != null) (it as? WebScreen)?.returnTo(address) })
                    // Where the website was left goes on top of the start that the app's look has of its own.
                    if (!changed || original || address == null || isFront(address)) continue
                }
                if (screens.isEmpty()) screens.add(start(index))
                val title = one.getString(TITLE)
                val game = if (changed && !original) address?.let { appOf(Uri.parse(it)) } else null
                val screen = when {
                    address == null -> ProductPage(this, one.getInt(APP))
                    game != null -> ProductPage(this, game)
                    else -> WebScreen(this, address, title, learns = title == null).also { it.returnTo(address) }
                }
                screens.add(screen.also { it.cameFrom = one.getInt(FROM) })
            }
        }
    }

    /** What is kept of the account that is being signed out. */
    fun forget() {
        for (name in listOf(WebScreen.PLACES, Search.RECENT)) {
            activity.getSharedPreferences(name, Context.MODE_PRIVATE).edit().clear().apply()
        }
    }

    /** Web pages cost far more memory than the rest, so those out of sight give theirs up. */
    fun trim() = stacks.forEach { screens -> screens.filter { it !== onView && !it.busy }.forEach { it.destroy() } }

    /**
     * Gives up what costs memory: a game takes it. A talk by voice goes on through a game, and ends
     * only with [everything], when the app closes or the account is signed out.
     */
    fun drop(everything: Boolean = false) {
        pause()
        // A game is about to take the memory; the app going away leaves notifications as they are.
        if (!everything) ChatWatch.stop(activity)
        stacks.forEach { screens -> screens.filter { everything || !it.busy }.forEach { it.destroy() } }
        if (everything) {
            voice?.destroy()
            // The chat outlives the screens.
            chat.changed = {}
        }
    }

    companion object {
        const val STORE = "https://store.steampowered.com"
        const val COMMUNITY = "https://steamcommunity.com"
        const val STORE_TAB = 0
        const val COMMUNITY_TAB = 1
        const val CHAT = 2
        private val TITLES = listOf(R.string.steam_store, R.string.steam_community, R.string.steam_chat)

        /** What a screen that can be opened again keeps of itself, see [Screen.keep]. */
        const val APP = "app"
        const val ADDRESS = "address"
        const val TITLE = "title"
        private const val TAB = "tab"
        private const val SCREENS = "screens"
        private const val BASE = "base"
        private const val FROM = "from"
        private const val ORIGINAL = "original"
        /** From this width on, the tabs and the three buttons of the store stand in one row, in dp. */
        private const val ONE_ROW_WIDTH = 400
        private const val LARGEST_TAB = 13
        private const val SMALLEST_TAB = 9

        /** Test builds set this; see [chat]. */
        var stand: (() -> Talks)? = null

        /** Whether [address] is the front page of the store or of the community. */
        private fun isFront(address: String): Boolean {
            val at = Uri.parse(address)
            return (at.host == "store.steampowered.com" || at.host == "steamcommunity.com") && at.pathSegments.isEmpty()
        }

        /** The game whose store page [address] is, if it is one. */
        fun appOf(address: Uri): Int? {
            if (address.host != "store.steampowered.com") return null
            val path = address.pathSegments
            return if (path.getOrNull(0) == "app") path.getOrNull(1)?.toIntOrNull() else null
        }
    }
}

/** What to say when Steam could not be asked. */
fun steamError(error: Throwable): Int = when (error) {
    is SteamException -> if (error.refused) R.string.error_web_session else R.string.error_steam_busy
    is UnknownHostException, is SocketTimeoutException, is ConnectException -> R.string.error_network
    else -> R.string.error_steam
}
