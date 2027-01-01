package app.gamedeck.steam

import android.content.Context
import android.content.res.ColorStateList
import android.text.Editable
import android.text.TextWatcher
import android.view.MotionEvent
import android.view.View
import android.view.ViewConfiguration
import android.view.inputmethod.EditorInfo
import android.view.inputmethod.InputMethodManager
import android.widget.Button
import android.widget.EditText
import android.widget.FrameLayout
import android.widget.LinearLayout
import android.widget.ListView
import android.widget.ScrollView
import android.widget.TextView
import app.gamedeck.Claimed
import app.gamedeck.Game
import app.gamedeck.R
import app.gamedeck.SidewaysScroll
import app.gamedeck.SteamException
import app.gamedeck.ask
import app.gamedeck.choose
import app.gamedeck.px
import app.gamedeck.refused
import app.gamedeck.themed
import app.gamedeck.toast
import org.json.JSONArray
import kotlin.math.abs

/** The way to sign in anew, which is the shell's to set; without it the store only says to. */
var signInAgain: (() -> Unit)? = null

/** Whether only a new sign-in gets past [error]. */
private fun signedOutBy(error: Throwable) =
    error is SteamException && error.refused || error is StoreStatus && (error.code == 401 || error.code == 403)

/** What to say when the store could not be asked, or would not do what was asked. */
fun storeError(error: Throwable): Int = when {
    signedOutBy(error) -> R.string.error_session_expired
    error is NoStorePage -> R.string.store_no_page
    error is StoreStatus && error.code == 429 -> R.string.store_busy
    error is StoreStatus || error is SteamException -> R.string.store_down
    else -> steamError(error)
}

/** Says why something pressed did not work, with the way to sign in where that is what it takes. */
internal fun SteamPage.complain(error: Throwable) {
    val again = signInAgain
    if (again != null && signedOutBy(error)) {
        activity.ask(activity.getString(R.string.error_session_expired), R.string.sign_in_again) { again() }
    } else {
        activity.toast(storeError(error))
    }
}

/** Why a screen is empty, with what gets past it: another try, or a new sign-in. */
internal fun Panel.failedStore(error: Throwable, reload: () -> Unit) {
    val again = signInAgain?.takeIf { signedOutBy(error) }
    failed(storeError(error))
    view.findViewById<Button>(R.id.state_retry).apply {
        setText(if (again != null) R.string.sign_in_again else R.string.try_again)
        setOnClickListener {
            if (again != null) {
                again()
            } else {
                busy()
                reload()
            }
        }
    }
}

/** The game of the account behind [appId], one taken for free in the store included. */
internal fun SteamPage.mine(appId: Int): Game? = owned(appId) ?: Claimed.find(activity, session.steamId, appId)

/** What [showItem] says of a game, and over it what the store knows: an add-on, or the player's already. */
internal fun showStoreItem(view: View, item: Item, page: SteamPage) {
    showItem(view, item, page.images)
    val context = view.context
    val owned = page.mine(item.appId) != null
    view.findViewById<TextView>(R.id.item_device).apply {
        visibility = if (item.device || item.addon) View.VISIBLE else View.GONE
        setText(if (item.device) R.string.store_device else R.string.store_addon)
        setTextColor(if (item.device) context.getColor(R.color.caution) else context.themed(R.attr.textMuted))
    }
    val price = view.findViewById<TextView>(R.id.price_final)
    if (owned) {
        view.findViewById<View>(R.id.price_discount).visibility = View.GONE
        view.findViewById<View>(R.id.price_original).visibility = View.GONE
        price.visibility = View.VISIBLE
        price.setText(R.string.in_library)
    }
    price.setTextColor(context.themed(if (owned) R.attr.accent else R.attr.text))
}

/** The store's front page: the ways into it, and a shelf of each kind, scrolled sideways. */
class StoreHome(page: SteamPage) : Screen(page) {
    private val shelves = LinearLayout(page.activity).apply {
        orientation = LinearLayout.VERTICAL
        setPadding(0, 0, 0, px(16))
    }
    private val scroll = ScrollView(page.activity).apply { addView(shelves) }
    private val panel = Panel(page.activity, scroll, true, { !scroll.canScrollVertically(-1) }, ::load)
    private val chips = Chips(page.activity)
    override val view = LinearLayout(page.activity).apply {
        orientation = LinearLayout.VERTICAL
        addView(chips.view, -1, -2)
        addView(panel.view, LinearLayout.LayoutParams(-1, 0, 1f))
    }
    private var asked = false
    private var genres = false

    /** The cards on the shelves, to be told of what has been bought or taken since. */
    private val cards = ArrayList<Pair<View, Item>>()

    init {
        val all = page.activity.getString(R.string.steam_catalogue)
        chips.add(all, R.drawable.ic_filter) { page.browse(all, Filter()) }
    }

    override fun shown() {
        if (!asked) load()
        cards.forEach { (card, item) -> showStoreItem(card, item, page) }
    }

    override fun top() = scroll.smoothScrollTo(0, 0)

    private fun load() {
        asked = true
        panel.busy()
        page.ask({ page.api.front() }) { result ->
            result.onSuccess(::show).onFailure {
                asked = false
                panel.failedStore(it, ::load)
            }
        }
        if (genres) return
        genres = true
        page.ask({ page.api.genres() }) { result ->
            result.onSuccess { kinds -> kinds.forEach { kind -> chips.add(kind.words) { page.browse(kind.words, Filter(genre = kind.value)) } } }
                .onFailure { genres = false }
        }
    }

    private fun show(front: List<Shelf>) {
        val activity = page.activity
        shelves.removeAllViews()
        cards.clear()
        // The wishlist is the player's own, so it is no chip among the kinds of games.
        val own = menuGroup(shelves)
        (own.layoutParams as LinearLayout.LayoutParams).setMargins(own.px(16), own.px(4), own.px(16), 0)
        menuRow(own, R.string.steam_wishlist, R.drawable.ic_star) { page.wishlist() }
        for (shelf in front) {
            val name = TextView(activity, null, 0, R.style.Section).apply { text = shelf.name }
            val all = TextView(activity, null, 0, R.style.Note).apply {
                setText(R.string.steam_show_all)
                setTextColor(activity.themed(R.attr.accent))
                setBackgroundResource(R.drawable.bg_row)
                gravity = android.view.Gravity.CENTER
                minHeight = px(40)
                setPadding(px(10), 0, px(10), 0)
                isFocusable = true
                setOnClickListener { page.browse(shelf.name, shelf.all) }
            }
            val head = LinearLayout(activity).apply {
                gravity = android.view.Gravity.CENTER_VERTICAL
                setPadding(px(16), px(10), px(6), px(2))
                addView(name, LinearLayout.LayoutParams(0, -2, 1f))
                addView(all, -2, -2)
            }
            shelves.addView(head, -1, -2)
            val row = LinearLayout(activity).apply { setPadding(px(16), 0, px(6), 0) }
            for (item in shelf.items) {
                val card = activity.layoutInflater.inflate(R.layout.item_card, row, false)
                card.clipToOutline = true
                // Both lines are kept for every name, so that the cards of a shelf are of one height.
                card.findViewById<TextView>(R.id.item_name).setLines(2)
                showStoreItem(card, item, page)
                card.setOnClickListener { page.product(item.appId) }
                cards += card to item
                row.addView(card)
            }
            shelves.addView(SidewaysScroll(activity).apply { addView(row) })
        }
        if (front.isEmpty()) panel.empty(R.string.search_none, R.drawable.ic_store) else panel.ready()
    }
}

/** A list of games, each opening its page, with chips over it that narrow or order it. */
abstract class ItemList(page: SteamPage) : Screen(page) {
    protected val list = ListView(page.activity).apply {
        divider = null
        clipToPadding = false
        setPadding(0, px(4), 0, px(12))
    }
    protected val rows = Listed<Item>(R.layout.item_store) { view, item -> bind(view, item) }
    protected val panel = Panel(page.activity, list, false, { !list.canScrollList(-1) }, { load() })
    protected val chips = Chips(page.activity)

    /** The panel, and over it whatever a list puts there. */
    protected val body = FrameLayout(page.activity).apply { addView(panel.view, -1, -1) }
    override val view: View = LinearLayout(page.activity).apply {
        orientation = LinearLayout.VERTICAL
        addView(chips.view, -1, -2)
        addView(body, LinearLayout.LayoutParams(-1, 0, 1f))
    }

    init {
        list.setOnItemClickListener { _, _, position, _ -> rows.items.getOrNull(position)?.let(::open) }
    }

    protected open fun open(item: Item) = page.product(item.appId)

    protected open fun bind(view: View, item: Item) = showStoreItem(view, item, page)

    protected abstract fun load()

    protected fun show(items: List<Item>, none: Int, icon: Int) {
        rows.items = items
        if (items.isEmpty()) panel.empty(none, icon) else panel.ready()
    }

    override fun shown() = rows.notifyDataSetChanged()

    override fun top() = list.smoothScrollToPosition(0)
}

/** The wished for games: those on sale can be picked out and put in order of price, and a cross or a swipe takes one off. */
class Wishlist(page: SteamPage) : ItemList(page) {
    private var seen = -1
    private var all = emptyList<Item>()
    private var sale = false
    private var order = 0
    override val title: String = page.activity.getString(R.string.steam_wishlist)
    private val orders = listOf(R.string.wish_order, R.string.wish_cheap, R.string.wish_dear).map(page.activity::getString)

    init {
        list.adapter = rows
        chips.add(page.activity.getString(R.string.steam_on_sale)) {
            sale = !sale
            it.chosen = sale
            arrange()
        }
        chips.add(orders[0], R.drawable.ic_sort) { chip ->
            page.activity.choose(page.activity.getString(R.string.steam_sort), orders, order) {
                order = it
                chip.text = orders[it]
                arrange()
            }
        }
        list.setOnTouchListener(Swipe(list) { rows.items.getOrNull(it)?.let(::remove) })
    }

    override fun shown() {
        super.shown()
        // Changed from a game's page since it was last read.
        if (seen != page.wishes) load()
    }

    override fun bind(view: View, item: Item) {
        super.bind(view, item)
        view.findViewById<View>(R.id.item_remove).apply {
            visibility = View.VISIBLE
            setOnClickListener { remove(item) }
        }
    }

    override fun load() {
        seen = page.wishes
        panel.busy()
        page.ask({ page.api.items(page.api.wishlistIds()) }) { result ->
            result.onSuccess {
                all = it
                arrange()
            }.onFailure {
                seen = -1
                panel.failedStore(it, ::load)
            }
        }
    }

    private fun arrange() {
        val picked = all.filter { !sale || it.discount > 0 }
        // What has no price yet comes after what has one, whichever way the prices run.
        fun priced(item: Item) = item.cents > 0 || item.free
        val shown = when (order) {
            1 -> picked.sortedWith(compareBy({ !priced(it) }, { it.cents }))
            2 -> picked.sortedWith(compareBy<Item> { !priced(it) }.thenByDescending { it.cents })
            else -> picked
        }
        // With nothing wished for there is nothing to narrow or order.
        chips.view.visibility = if (all.isEmpty()) View.GONE else View.VISIBLE
        show(shown, if (all.isEmpty()) R.string.wishlist_empty else R.string.search_none, R.drawable.ic_star)
        if (all.isEmpty()) offerStore()
    }

    private fun offerStore() {
        panel.view.findViewById<Button>(R.id.state_retry).apply {
            visibility = View.VISIBLE
            setText(R.string.store_go)
            setOnClickListener {
                // Once to the store's tab, and again to where that tab starts.
                page.select(SteamPage.STORE_TAB)
                page.select(SteamPage.STORE_TAB)
            }
        }
    }

    private fun remove(item: Item) {
        page.activity.ask(page.activity.getString(R.string.wish_remove_question, item.name), R.string.wish_remove, danger = true) {
            page.ask({ page.api.wish(item.appId, false) }) { result ->
                result.onSuccess {
                    page.wishes++
                    seen = page.wishes
                    all = all.filter { it.appId != item.appId }
                    arrange()
                }.onFailure(page::complain)
            }
        }
    }
}

/** A row of a list dragged far enough sideways, and let go, is told to [gone]. */
private class Swipe(private val list: ListView, private val gone: (Int) -> Unit) : View.OnTouchListener {
    private var row: View? = null
    private var position = 0
    private var fromX = 0f
    private var fromY = 0f
    private var dragging = false
    private val slop = ViewConfiguration.get(list.context).scaledTouchSlop

    override fun onTouch(view: View, event: MotionEvent): Boolean {
        when (event.actionMasked) {
            MotionEvent.ACTION_DOWN -> {
                position = list.pointToPosition(event.x.toInt(), event.y.toInt())
                row = list.getChildAt(position - list.firstVisiblePosition)
                fromX = event.x
                fromY = event.y
                dragging = false
            }
            MotionEvent.ACTION_MOVE -> {
                val across = event.x - fromX
                if (!dragging && row != null && abs(across) > slop && abs(across) > abs(event.y - fromY)) {
                    dragging = true
                    list.parent.requestDisallowInterceptTouchEvent(true)
                    // The list must not take what follows for a press.
                    val cancel = MotionEvent.obtain(event).apply { action = MotionEvent.ACTION_CANCEL }
                    list.onTouchEvent(cancel)
                    cancel.recycle()
                }
                if (dragging) row?.translationX = across
            }
            MotionEvent.ACTION_UP, MotionEvent.ACTION_CANCEL -> if (dragging) {
                dragging = false
                row?.translationX = 0f
                if (event.actionMasked == MotionEvent.ACTION_UP && abs(event.x - fromX) > list.width / 3) gone(position)
                return true
            }
        }
        return dragging
    }
}

/** The store's games, narrowed by genre, price and sale, a page at a time. */
open class Browse(page: SteamPage, name: String?, private var filter: Filter) : ItemList(page) {
    override val title: String? = name

    /** The words searched for, if any. */
    protected open val term get() = ""

    protected val narrowed get() = !filter.none

    private var round = 0
    private var next = 0
    private var loaded = false
    private val more = TextView(page.activity, null, 0, R.style.Secondary).apply {
        setText(R.string.steam_more_results)
        visibility = View.GONE
        setOnClickListener { fetch(next, append = true) }
    }

    init {
        val footer = FrameLayout(page.activity).apply {
            setPadding(px(12), px(4), px(12), px(4))
            addView(more, FrameLayout.LayoutParams(-2, px(36), android.view.Gravity.CENTER_HORIZONTAL))
        }
        list.addFooterView(footer, null, false)
        list.adapter = rows
        val genre = chips.add(page.activity.getString(R.string.game_genres)) { chip -> pickGenre(chip) }
        if (filter.genre != 0) {
            genre.chosen = true
            name?.let { genre.text = it }
        }
        chips.add(page.activity.getString(R.string.steam_price)) { chip -> pickPrice(chip) }
        chips.add(page.activity.getString(R.string.steam_on_sale)) {
            filter = filter.copy(sale = !filter.sale)
            it.chosen = filter.sale
            load()
        }.chosen = filter.sale
    }

    private fun pickGenre(chip: TextView) = page.ask({ page.api.genres() }) { result ->
        result.onSuccess { kinds ->
            val all = listOf(StoreChoice(page.activity.getString(R.string.steam_genre_any), 0)) + kinds
            val now = all.indexOfFirst { it.value == filter.genre }
            page.activity.choose(page.activity.getString(R.string.game_genres), all.map { it.words }, now) {
                filter = filter.copy(genre = all[it].value)
                chip.chosen = filter.genre != 0
                chip.text = if (filter.genre != 0) all[it].words else page.activity.getString(R.string.game_genres)
                load()
            }
        }.onFailure(page::complain)
    }

    private fun pickPrice(chip: TextView) = page.ask({ page.api.prices() }) { result ->
        result.onSuccess { stops ->
            val now = stops.indexOfFirst { it.value == filter.price }
            page.activity.choose(page.activity.getString(R.string.steam_price), stops.map { it.words }, now) {
                filter = filter.copy(price = stops[it].value)
                chip.chosen = filter.price != null
                chip.text = if (filter.price != null) stops[it].words else page.activity.getString(R.string.steam_price)
                load()
            }
        }.onFailure(page::complain)
    }

    override fun shown() {
        super.shown()
        if (!loaded) load()
    }

    override fun load() {
        loaded = true
        fetch(0, append = false)
    }

    /** Fetches from [start] of the store's search; [append] adds to what is listed. */
    private fun fetch(start: Int, append: Boolean) {
        val asked = term
        val narrow = filter
        val now = ++round
        if (!append) {
            more.visibility = View.GONE
            panel.busy()
        }
        more.isEnabled = false
        page.ask({
            // Words alone are answered as they are typed, by what Steam suggests for them. It suggests
            // only so many, so what is asked for after them is the whole search, from its beginning.
            if (!append && narrow.none && asked.isNotEmpty()) {
                val found = page.api.search(asked)
                Triple(found, found.isNotEmpty(), 0)
            } else {
                val (found, further) = page.api.browse(asked, narrow, start)
                Triple(found, further, start + StoreApi.PAGE)
            }
        }) { result ->
            // An older search can answer after a newer one.
            if (now != round) return@ask
            more.isEnabled = true
            result.onSuccess { (items, further, then) ->
                next = then
                more.visibility = if (further) View.VISIBLE else View.GONE
                val before = if (append) rows.items.size else 0
                val all = if (append) (rows.items + items).distinctBy { it.appId } else items
                show(all, R.string.search_none, R.drawable.ic_search)
                if (!append) list.setSelection(0)
                // A page may hold nothing but what was suggested already.
                if (append && further && all.size == before) fetch(next, append = true)
            }.onFailure {
                if (!append) {
                    loaded = false
                    // What was listed answered something else.
                    rows.items = emptyList()
                    panel.reset()
                    panel.failedStore(it, ::load)
                } else {
                    page.complain(it)
                }
            }
        }
    }

    /** Drops what is on the way: its answer is no longer wanted. */
    protected fun drop() {
        round++
        more.visibility = View.GONE
        rows.items = emptyList()
        panel.reset()
    }
}

/** The search: its field is in the bar, what it finds is here, and before that what was searched lately and what sells. */
class Search(page: SteamPage) : Browse(page, null, Filter()) {
    private val field: EditText = page.activity.findViewById(R.id.steam_query)
    private var words = ""
    private val later = Runnable { load() }
    private val recent = LinearLayout(page.activity).apply {
        orientation = LinearLayout.VERTICAL
        setPadding(px(12), 0, px(12), px(16))
    }
    private val before = ScrollView(page.activity).apply { addView(recent) }
    private val prefs get() = page.activity.getSharedPreferences(RECENT, Context.MODE_PRIVATE)
    private var popular: List<Item> = emptyList()
    private var askedPopular = false
    private val cross = page.activity.getDrawable(R.drawable.ic_close)!!.mutate().apply {
        setTintList(ColorStateList.valueOf(page.activity.themed(R.attr.textMuted)))
    }
    private val watcher = object : TextWatcher {
        override fun beforeTextChanged(s: CharSequence?, start: Int, count: Int, after: Int) {}

        override fun onTextChanged(s: CharSequence?, start: Int, before: Int, count: Int) {}

        override fun afterTextChanged(s: Editable) {
            crossed()
            val typed = s.toString().trim()
            if (typed == words) return
            words = typed
            view.removeCallbacks(later)
            // Not at every letter.
            view.postDelayed(later, 400)
        }
    }

    private val keyboard get() = page.activity.getSystemService(InputMethodManager::class.java)

    override val term get() = words

    init {
        body.addView(before, -1, -1)
        // On a phone on its side the keyboard leaves room for a result or for the chips, not for both.
        view.addOnLayoutChangeListener { _, _, top, _, bottom, _, _, _, _ ->
            val wanted = if (bottom - top < view.px(LOW)) View.GONE else View.VISIBLE
            if (chips.view.visibility != wanted) view.post { chips.view.visibility = wanted }
        }
    }

    override fun shown() {
        field.setText(words)
        field.setSelection(words.length)
        field.addTextChangedListener(watcher)
        crossed()
        field.setOnTouchListener { _, event ->
            val onCross = field.text.isNotEmpty() && event.x > field.width - field.totalPaddingEnd
            if (onCross && event.action == MotionEvent.ACTION_UP) field.setText("")
            onCross
        }
        field.setOnEditorActionListener { _, action, _ ->
            (action == EditorInfo.IME_ACTION_SEARCH).also {
                if (it) {
                    remember(words)
                    keyboard.hideSoftInputFromWindow(field.windowToken, 0)
                }
            }
        }
        if (words.isEmpty()) {
            field.post {
                field.requestFocus()
                keyboard.showSoftInput(field, 0)
            }
        }
        super.shown()
    }

    override fun hidden() {
        field.removeTextChangedListener(watcher)
        field.setOnTouchListener(null)
        keyboard.hideSoftInputFromWindow(field.windowToken, 0)
    }

    /** The cross that empties the field is there while there is something to empty. */
    private fun crossed() {
        cross.setBounds(0, 0, field.px(20), field.px(20))
        field.setCompoundDrawablesRelative(null, null, cross.takeIf { field.text.isNotEmpty() }, null)
    }

    override fun open(item: Item) {
        remember(words)
        super.open(item)
    }

    override fun load() {
        if (words.isEmpty() && !narrowed) {
            drop()
            offer()
        } else {
            before.visibility = View.GONE
            super.load()
        }
    }

    private fun searched(): List<String> = JSONArray(prefs.getString(page.session.steamId, "[]")).let { all ->
        List(all.length(), all::getString)
    }

    private fun remember(term: String) {
        if (term.isEmpty()) return
        val all = (listOf(term) + searched().filterNot { it.equals(term, ignoreCase = true) }).take(KEPT)
        prefs.edit().putString(page.session.steamId, JSONArray(all).toString()).apply()
    }

    private fun heading(words: Int) = recent.addView(
        TextView(page.activity, null, 0, R.style.Section).apply { setText(words) },
    )

    private fun offer() {
        recent.removeAllViews()
        before.visibility = View.VISIBLE
        val all = searched()
        if (all.isNotEmpty()) {
            heading(R.string.steam_recent)
            val group = menuGroup(recent)
            for (term in all) menuRow(group, term, R.drawable.ic_timer) { field.setText(term) }
            menuRow(group, page.activity.getString(R.string.steam_clear), R.drawable.ic_delete) {
                prefs.edit().remove(page.session.steamId).apply()
                offer()
            }
        }
        if (popular.isEmpty()) return askPopular()
        heading(R.string.store_popular)
        for (item in popular) {
            val row = page.activity.layoutInflater.inflate(R.layout.item_store, recent, false)
            row.setBackgroundResource(R.drawable.bg_row)
            // The column has its margins already.
            row.setPadding(0, row.paddingTop, 0, row.paddingBottom)
            showStoreItem(row, item, page)
            row.isFocusable = true
            row.setOnClickListener { page.product(item.appId) }
            recent.addView(row)
        }
    }

    private fun askPopular() {
        if (askedPopular) return
        askedPopular = true
        page.ask({ page.api.browse("", Filter(list = "topsellers"), 0).first.take(POPULAR) }) { result ->
            result.onSuccess {
                popular = it
                if (it.isNotEmpty() && words.isEmpty() && !narrowed) offer()
            }.onFailure { askedPopular = false }
        }
    }

    companion object {
        const val RECENT = "recent"
        private const val KEPT = 8
        private const val POPULAR = 10

        /** With less height than this, in dp, the chips make way for what was found. */
        private const val LOW = 240
    }
}
