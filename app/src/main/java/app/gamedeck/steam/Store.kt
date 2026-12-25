package app.gamedeck.steam

import android.app.Dialog
import android.text.Editable
import android.text.Html
import android.text.TextWatcher
import android.view.View
import android.view.WindowInsets
import android.view.WindowInsetsController
import android.view.inputmethod.EditorInfo
import android.view.inputmethod.InputMethodManager
import android.widget.Button
import android.widget.EditText
import android.widget.HorizontalScrollView
import android.widget.ImageView
import android.widget.LinearLayout
import android.widget.ListView
import android.widget.ScrollView
import android.widget.TextView
import app.gamedeck.R
import app.gamedeck.px
import app.gamedeck.toast

/** The store's front page: a shelf of each kind, scrolled sideways. */
class StoreHome(page: SteamPage) : Screen(page) {
    private val shelves = LinearLayout(page.activity).apply {
        orientation = LinearLayout.VERTICAL
        setPadding(0, 0, 0, px(16))
    }
    private val scroll = ScrollView(page.activity).apply { addView(shelves) }
    private val panel = Panel(page.activity, scroll, true, { !scroll.canScrollVertically(-1) }, ::load)
    override val view get() = panel.view
    private var asked = false

    override fun shown() {
        if (!asked) load()
    }

    override fun top() = scroll.smoothScrollTo(0, 0)

    private fun load() {
        asked = true
        panel.busy()
        page.ask({ page.api.front() }) { result ->
            result.onSuccess(::show).onFailure {
                asked = false
                panel.failed(page.describe(it))
            }
        }
    }

    private fun show(front: List<Shelf>) {
        val activity = page.activity
        shelves.removeAllViews()
        for (shelf in front) {
            val name = TextView(activity, null, 0, R.style.Section).apply { text = shelf.name }
            shelves.addView(name, LinearLayout.LayoutParams(-2, -2).apply {
                marginStart = name.px(16)
                topMargin = name.px(14)
                bottomMargin = name.px(8)
            })
            val row = LinearLayout(activity).apply { setPadding(px(16), 0, px(6), 0) }
            for (item in shelf.items) {
                val card = activity.layoutInflater.inflate(R.layout.item_card, row, false)
                card.clipToOutline = true
                showItem(card, item, page.images)
                card.setOnClickListener { page.product(item.appId) }
                row.addView(card)
            }
            shelves.addView(HorizontalScrollView(activity).apply {
                isHorizontalScrollBarEnabled = false
                addView(row)
            })
        }
        if (front.isEmpty()) panel.empty(R.string.search_none, R.drawable.ic_store) else panel.ready()
    }
}

/** A list of games, each opening its page: the search and the wishlist. */
abstract class ItemList(page: SteamPage) : Screen(page) {
    private val list = ListView(page.activity).apply {
        divider = null
        clipToPadding = false
        setPadding(0, px(4), 0, px(12))
    }
    private val rows = Listed<Item>(R.layout.item_store) { view, item -> showItem(view, item, page.images) }
    protected val panel = Panel(page.activity, list, false, { !list.canScrollList(-1) }, { load() })
    override val view: View get() = panel.view

    init {
        list.adapter = rows
        list.setOnItemClickListener { _, _, position, _ -> page.product(rows.items[position].appId) }
    }

    protected abstract fun load()

    protected fun show(items: List<Item>, none: Int, icon: Int) {
        rows.items = items
        if (items.isEmpty()) panel.empty(none, icon) else panel.ready()
    }

    override fun top() = list.smoothScrollToPosition(0)
}

class Wishlist(page: SteamPage) : ItemList(page) {
    private var seen = -1

    override fun shown() {
        // Changed from a game's page since it was last read.
        if (seen != page.wishes) load()
    }

    override fun load() {
        seen = page.wishes
        panel.busy()
        page.ask({ page.api.items(page.api.wishlistIds()) }) { result ->
            result.onSuccess { show(it, R.string.wishlist_empty, R.drawable.ic_star) }.onFailure {
                seen = -1
                panel.failed(page.describe(it))
            }
        }
    }
}

/** The search: its field is in the bar, and what it finds is here. */
class Search(page: SteamPage) : ItemList(page) {
    private val field: EditText = page.activity.findViewById(R.id.steam_query)
    private var words = ""
    private var round = 0
    private val later = Runnable { load() }
    private val watcher = object : TextWatcher {
        override fun beforeTextChanged(s: CharSequence?, start: Int, count: Int, after: Int) {}

        override fun onTextChanged(s: CharSequence?, start: Int, before: Int, count: Int) {}

        override fun afterTextChanged(s: Editable) {
            val typed = s.toString().trim()
            if (typed == words) return
            words = typed
            view.removeCallbacks(later)
            // Not at every letter.
            view.postDelayed(later, 400)
        }
    }

    private val keyboard get() = page.activity.getSystemService(InputMethodManager::class.java)

    override fun shown() {
        field.setText(words)
        field.setSelection(words.length)
        field.addTextChangedListener(watcher)
        field.setOnEditorActionListener { _, action, _ ->
            (action == EditorInfo.IME_ACTION_SEARCH).also { if (it) keyboard.hideSoftInputFromWindow(field.windowToken, 0) }
        }
        if (words.isEmpty()) {
            field.post {
                field.requestFocus()
                keyboard.showSoftInput(field, 0)
            }
        }
    }

    override fun hidden() {
        field.removeTextChangedListener(watcher)
        keyboard.hideSoftInputFromWindow(field.windowToken, 0)
    }

    override fun load() {
        val asked = words
        val now = ++round
        if (asked.isEmpty()) {
            panel.done()
            return
        }
        panel.busy()
        page.ask({ page.api.search(asked) }) { result ->
            // An older search can answer after a newer one.
            if (now != round) return@ask
            result.onSuccess { show(it, R.string.search_none, R.drawable.ic_search) }.onFailure { panel.failed(page.describe(it)) }
        }
    }
}

/** A game in the store. */
class ProductPage(page: SteamPage, private val appId: Int) : Screen(page) {
    private val content = page.activity.layoutInflater.inflate(R.layout.page_product, null) as ScrollView
    private val panel = Panel(page.activity, content, false, { !content.canScrollVertically(-1) }, ::load)
    override val view get() = panel.view
    override var title: String = ""
        private set
    private var asked = false
    private var wished: Boolean? = null

    private fun <T : View> part(id: Int): T = content.findViewById(id)

    override fun shown() {
        if (!asked) load() else buttons()
    }

    override fun top() = content.smoothScrollTo(0, 0)

    private fun load() {
        asked = true
        panel.busy()
        page.ask({ page.api.product(appId) }) { result ->
            result.onSuccess(::show).onFailure {
                asked = false
                panel.failed(page.describe(it))
            }
        }
        page.ask({ appId in page.api.wishlistIds() }) { result ->
            wished = result.getOrNull()
            buttons()
        }
    }

    private var product: Product? = null

    private fun show(game: Product) {
        product = game
        val item = game.item
        title = item.name
        page.retitled(this)
        showPicture(part(R.id.product_art), item.image, page.images, Int.MAX_VALUE)
        part<TextView>(R.id.product_name).text = item.name
        part<TextView>(R.id.product_review).apply {
            text = item.review
            visibility = if (item.review == null) View.GONE else View.VISIBLE
        }
        showPrice(part(R.id.price), item)
        screenshots(game)
        part<TextView>(R.id.product_about).text = Html.fromHtml(game.about, Html.FROM_HTML_MODE_COMPACT)
        facts(game)
        val needs = Html.fromHtml(game.requirements, Html.FROM_HTML_MODE_COMPACT).toString().trim()
        part<TextView>(R.id.product_requirements).text = needs
        part<View>(R.id.product_requirements_title).visibility = if (needs.isEmpty()) View.GONE else View.VISIBLE
        links()
        buttons()
        panel.ready()
    }

    private fun screenshots(game: Product) {
        val row = part<LinearLayout>(R.id.product_shots)
        row.removeAllViews()
        for ((small, large) in game.screenshots) {
            val shot = ImageView(page.activity).apply {
                setBackgroundResource(R.drawable.bg_panel)
                clipToOutline = true
                isFocusable = true
                setOnClickListener { enlarge(large) }
            }
            row.addView(shot, LinearLayout.LayoutParams(row.px(220), row.px(124)).apply { marginEnd = row.px(10) })
            page.images.picture(shot, small, row.px(220))
        }
    }

    /** A screenshot over the whole screen, until it is touched. */
    private fun enlarge(address: String) {
        val dialog = Dialog(page.activity, android.R.style.Theme_Material_NoActionBar_Fullscreen)
        val picture = ImageView(page.activity).apply {
            setBackgroundColor(android.graphics.Color.BLACK)
            setOnClickListener { dialog.dismiss() }
        }
        dialog.setContentView(picture)
        dialog.show()
        dialog.window?.insetsController?.apply {
            systemBarsBehavior = WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE
            hide(WindowInsets.Type.systemBars())
        }
        page.images.picture(picture, address)
    }

    private fun facts(game: Product) {
        val group = part<LinearLayout>(R.id.product_facts)
        group.removeAllViews()
        val facts = listOf(
            R.string.game_developer to game.developers,
            R.string.game_publisher to game.publishers,
            R.string.game_released to game.released,
            R.string.game_genres to game.genres,
        )
        for ((name, value) in facts) {
            if (value.isEmpty()) continue
            val row = page.activity.layoutInflater.inflate(R.layout.item_fact, group, false)
            row.findViewById<TextView>(R.id.fact_name).setText(name)
            row.findViewById<TextView>(R.id.fact_value).text = value
            group.addView(row)
        }
    }

    private fun links() {
        val links = part<LinearLayout>(R.id.product_links)
        links.removeAllViews()
        fun link(words: Int, address: String) {
            val button = Button(page.activity, null, 0, R.style.Secondary).apply {
                setText(words)
                setOnClickListener { page.site(address) }
            }
            links.addView(button, LinearLayout.LayoutParams(-1, links.px(48)).apply { topMargin = links.px(10) })
        }
        link(R.string.game_full_page, "${SteamPage.STORE}/app/$appId/")
        link(R.string.game_discuss, "${SteamPage.COMMUNITY}/app/$appId/")
    }

    private fun buttons() {
        val item = product?.item ?: return
        val owned = page.owned(appId)
        part<Button>(R.id.product_buy).apply {
            visibility = if (owned == null && item.free) View.GONE else View.VISIBLE
            setText(if (owned != null) R.string.in_library else R.string.store_buy)
            setOnClickListener {
                if (owned != null) page.openGame(owned) else page.site("${SteamPage.STORE}/app/$appId/#game_area_purchase")
            }
        }
        part<Button>(R.id.product_wish).apply {
            val on = wished
            visibility = if (owned != null || on == null) View.GONE else View.VISIBLE
            setText(if (on == true) R.string.wish_remove else R.string.wish_add)
            setOnClickListener {
                val next = wished != true
                isEnabled = false
                page.ask({ page.api.wish(appId, next) }) { result ->
                    isEnabled = true
                    result.onSuccess {
                        wished = next
                        page.wishes++
                        buttons()
                    }.onFailure { page.activity.toast(page.describe(it)) }
                }
            }
        }
    }
}
