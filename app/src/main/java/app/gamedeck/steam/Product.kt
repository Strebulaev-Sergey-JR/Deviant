package app.gamedeck.steam

import android.content.Intent
import android.graphics.Typeface
import android.os.Bundle
import android.text.Html
import android.text.SpannableStringBuilder
import android.text.TextUtils
import android.text.style.RelativeSizeSpan
import android.view.View
import android.widget.Button
import android.widget.FrameLayout
import android.widget.ImageView
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.TextView
import app.gamedeck.Claimed
import app.gamedeck.Downloads
import app.gamedeck.Game
import app.gamedeck.Games
import app.gamedeck.R
import app.gamedeck.ask
import app.gamedeck.choose
import app.gamedeck.playTime
import app.gamedeck.px
import app.gamedeck.themed
import app.gamedeck.toast

/** A game in the store. */
class ProductPage(page: SteamPage, private val appId: Int) : Screen(page) {
    private val content = page.activity.layoutInflater.inflate(R.layout.page_product, null) as ScrollView
    private val panel = Panel(page.activity, content, false, { !content.canScrollVertically(-1) }, ::load)
    override val view get() = panel.view
    override var title: String = ""
        private set
    private var asked = false
    private var wished: Boolean? = null
    private var product: Product? = null
    private var verdict: Verdict? = null

    /** The button of each edition on the page, to say what is in the cart. */
    private val editionButtons = ArrayList<Pair<Button, Edition>>()

    private fun <T : View> part(id: Int): T = content.findViewById(id)

    init {
        content.setOnScrollChangeListener { _, _, _, _, _ -> head() }
    }

    /** The name stands under the picture; the bar says it only once that has scrolled out of sight. */
    private fun head() {
        val name = part<View>(R.id.product_name)
        val next = product?.item?.name?.takeIf { name.bottom > 0 && content.scrollY >= name.bottom }.orEmpty()
        if (next == title) return
        title = next
        page.retitled(this)
    }

    override fun shown() {
        if (!asked) load() else buttons()
    }

    override fun top() = content.smoothScrollTo(0, 0)

    override fun keep() = Bundle().apply { putInt(SteamPage.APP, appId) }

    private fun load() {
        asked = true
        panel.busy()
        val activity = page.activity
        page.ask({
            // The page is worth having without the verdict, which says nothing of a device or an add-on.
            val game = page.api.product(appId)
            val plain = game.item.device || game.item.addon
            game to if (plain) null else runCatching { Verdict.of(activity, appId, game.needs) }.getOrNull()
        }) { result ->
            result.onSuccess { (game, fit) ->
                verdict = fit
                show(game)
            }.onFailure {
                asked = false
                panel.failedStore(it, ::load)
            }
        }
        page.ask({ appId in page.api.wishlistIds() }) { result ->
            wished = result.getOrNull()
            buttons()
        }
        // None to show is better than a word about why.
        page.ask({ page.api.reviews(appId) }) { result -> result.onSuccess(::reviews) }
    }

    private fun show(game: Product) {
        product = game
        val item = game.item
        head()
        showPicture(part(R.id.product_art), item.image, page.images, Int.MAX_VALUE)
        part<TextView>(R.id.product_name).text = item.name
        part<View>(R.id.product_kind).visibility = if (item.addon) View.VISIBLE else View.GONE
        part<TextView>(R.id.product_review).apply {
            text = item.review
            visibility = if (item.review == null) View.GONE else View.VISIBLE
        }
        showPrice(part(R.id.price), item)
        part<TextView>(R.id.product_soon).apply {
            visibility = if (game.comingSoon) View.VISIBLE else View.GONE
            text = if (game.released.isEmpty()) {
                page.activity.getString(R.string.store_coming_soon)
            } else {
                page.activity.getString(R.string.store_coming_date, game.released)
            }
        }
        fit(item)
        media(game)
        about(game)
        facts(game)
        requirements(game)
        links()
        shares(item)
        buttons()
        panel.ready()
        if (!item.free && !item.device) page.ask({ page.api.editions(appId) }) { result -> result.onSuccess(::editions) }
        if (game.addons.isNotEmpty()) {
            page.ask({ page.api.items(game.addons.take(ADDONS)) }) { result -> result.onSuccess { addons(it, game) } }
        }
    }

    private fun fit(item: Item) {
        val fit = verdict
        part<View>(R.id.product_fit).visibility = if (fit == null && !item.device) View.GONE else View.VISIBLE
        part<TextView>(R.id.product_fit_words).apply {
            setText(fit?.words ?: R.string.store_device)
            setTextColor(fit?.colour ?: page.activity.getColor(R.color.caution))
        }
        part<TextView>(R.id.product_fit_why).apply {
            text = fit?.reasons?.joinToString("\n")
            visibility = if (fit == null || fit.reasons.isEmpty()) View.GONE else View.VISIBLE
        }
    }

    /** The store's few sentences, and the whole description behind a press. */
    private fun about(game: Product) {
        val words = part<TextView>(R.id.product_about)
        val brief = Html.fromHtml(game.about, Html.FROM_HTML_MODE_COMPACT).trim()
        // Steam's headings are written much larger than the rest, which here they are not.
        val rich = SpannableStringBuilder(Html.fromHtml(game.details, Html.FROM_HTML_MODE_COMPACT))
        rich.getSpans(0, rich.length, RelativeSizeSpan::class.java).forEach(rich::removeSpan)
        val whole = rich.trim()
        var open = false
        fun say() {
            words.text = if (open) whole else brief
            // Opened it is a block of its own, apart from what follows.
            words.setBackgroundResource(if (open) R.drawable.bg_group else 0)
            val edge = if (open) words.px(14) else 0
            words.setPadding(edge, edge, edge, edge)
        }
        say()
        part<Button>(R.id.product_more).apply {
            visibility = if (whole.isEmpty()) View.GONE else View.VISIBLE
            setText(R.string.store_more_about)
            setOnClickListener {
                open = !open
                say()
                setText(if (open) R.string.store_less else R.string.store_more_about)
            }
        }
    }

    /** A card for the least a computer needs and one for what is advised, a labelled line each. */
    private fun requirements(game: Product) {
        val cards = part<LinearLayout>(R.id.product_requirements)
        cards.removeAllViews()
        val activity = page.activity
        val sets = listOf(R.string.game_requirements_min to game.minimum, R.string.game_requirements_rec to game.recommended)
        for ((name, html) in sets) {
            val lines = Requirements.lines(html)
            if (lines.isEmpty()) continue
            val card = LinearLayout(activity, null, 0, R.style.Group)
            val heading = TextView(activity, null, 0, R.style.Body).apply {
                setText(name)
                typeface = Typeface.create("sans-serif-medium", Typeface.NORMAL)
                isAccessibilityHeading = true
                setPadding(px(16), px(10), px(16), px(10))
            }
            card.addView(heading)
            for (line in lines) {
                val row = activity.layoutInflater.inflate(R.layout.item_fact, card, false)
                row.setPadding(row.paddingLeft, row.px(6), row.paddingRight, row.px(6))
                row.findViewById<TextView>(R.id.fact_name).apply {
                    text = line.label
                    visibility = if (line.label == null) View.GONE else View.VISIBLE
                }
                row.findViewById<TextView>(R.id.fact_value).apply {
                    text = line.value
                    visibility = if (line.value.isEmpty()) View.GONE else View.VISIBLE
                }
                card.addView(row)
            }
            cards.addView(card, LinearLayout.LayoutParams(-1, -2).apply { topMargin = cards.px(8) })
        }
        part<Button>(R.id.product_requirements_title).apply {
            visibility = if (cards.childCount == 0) View.GONE else View.VISIBLE
            fun arrow() = setCompoundDrawablesRelativeWithIntrinsicBounds(
                0, 0, if (cards.visibility == View.VISIBLE) R.drawable.ic_up else R.drawable.ic_expand, 0,
            )
            arrow()
            setOnClickListener {
                cards.visibility = if (cards.visibility == View.VISIBLE) View.GONE else View.VISIBLE
                arrow()
            }
        }
    }

    /** The videos first, then the pictures, all in one line. */
    private fun media(game: Product) {
        val row = part<LinearLayout>(R.id.product_shots)
        row.removeAllViews()
        fun tile(picture: String, open: () -> Unit): FrameLayout {
            val shot = ImageView(page.activity)
            val tile = FrameLayout(page.activity).apply {
                setBackgroundResource(R.drawable.bg_panel)
                clipToOutline = true
                isFocusable = true
                setOnClickListener { open() }
                addView(shot, -1, -1)
            }
            row.addView(tile, LinearLayout.LayoutParams(row.px(220), row.px(124)).apply { marginEnd = row.px(10) })
            page.images.picture(shot, picture, row.px(220))
            return tile
        }
        for (trailer in game.trailers.take(TRAILERS)) {
            val tile = tile(trailer.picture) { Viewer.play(page.activity, trailer) }
            tile.contentDescription = trailer.name
            val mark = ImageView(page.activity).apply {
                setImageResource(R.drawable.ic_play)
                setBackgroundResource(R.drawable.bg_circle)
                setPadding(px(10), px(10), px(10), px(10))
            }
            tile.addView(mark, FrameLayout.LayoutParams(row.px(48), row.px(48), android.view.Gravity.CENTER))
        }
        val large = game.screenshots.map { it.second }
        game.screenshots.forEachIndexed { index, (small, _) -> tile(small) { Viewer.gallery(page.activity, page.images, large, index) } }
    }

    private fun editions(options: List<Edition>) {
        val activity = page.activity
        val group = part<LinearLayout>(R.id.product_editions)
        group.removeAllViews()
        editionButtons.clear()
        // A single way to buy it is the button at the top already.
        if (options.size < 2) return buttons()
        for (option in options) {
            val words = LinearLayout(activity).apply {
                orientation = LinearLayout.VERTICAL
                addView(TextView(activity, null, 0, R.style.Body).apply { text = option.name })
            }
            val price = activity.layoutInflater.inflate(R.layout.price, words, false)
            showPrice(
                price,
                Item(appId, option.name, null, price = option.price, original = option.original, discount = option.discount),
            )
            words.addView(price)
            val button = Button(activity, null, 0, R.style.Secondary)
            val block = LinearLayout(activity).apply {
                gravity = android.view.Gravity.CENTER_VERTICAL
                setBackgroundResource(R.drawable.bg_group)
                setPadding(px(14), px(10), px(10), px(10))
                addView(words, LinearLayout.LayoutParams(0, -2, 1f))
                addView(button, LinearLayout.LayoutParams(-2, px(36)).apply { marginStart = px(10) })
            }
            group.addView(block, LinearLayout.LayoutParams(-1, -2).apply { bottomMargin = group.px(8) })
            editionButtons += button to option
        }
        buttons()
    }

    private fun addons(items: List<Item>, game: Product) {
        val activity = page.activity
        val group = part<LinearLayout>(R.id.product_addons)
        group.removeAllViews()
        part<View>(R.id.product_addons_box).visibility = if (items.isEmpty()) View.GONE else View.VISIBLE
        for (item in items) {
            val row = activity.layoutInflater.inflate(R.layout.item_store, group, false)
            row.setBackgroundResource(R.drawable.bg_row)
            row.setPadding(0, row.paddingTop, 0, row.paddingBottom)
            showStoreItem(row, item, page)
            // Everything in this list is an add-on, which its heading says.
            row.findViewById<View>(R.id.item_device).visibility = View.GONE
            row.isFocusable = true
            row.setOnClickListener { page.product(item.appId) }
            group.addView(row)
        }
        if (game.addons.size > ADDONS) {
            val all = Button(activity, null, 0, R.style.Secondary).apply {
                setText(R.string.store_all_addons)
                setOnClickListener { page.site("${SteamPage.STORE}/dlc/$appId/", game.item.name) }
            }
            group.addView(all, LinearLayout.LayoutParams(-2, group.px(36)).apply { gravity = android.view.Gravity.CENTER_HORIZONTAL })
        }
    }

    private fun reviews(reviews: List<Review>) {
        val activity = page.activity
        part<View>(R.id.product_reviews_title).visibility = if (reviews.isEmpty()) View.GONE else View.VISIBLE
        val group = part<LinearLayout>(R.id.product_reviews)
        group.removeAllViews()
        if (reviews.isEmpty()) return
        for (review in reviews) {
            val mark = TextView(activity, null, 0, R.style.Note).apply {
                val said = activity.getString(if (review.up) R.string.review_up else R.string.review_down)
                text = if (review.minutes > 0) "$said · ${activity.playTime(review.minutes)}" else said
                setTextColor(if (review.up) activity.themed(R.attr.accent) else activity.getColor(R.color.danger))
            }
            val words = TextView(activity, null, 0, R.style.Body).apply {
                text = review.words
                maxLines = SHORT
                ellipsize = TextUtils.TruncateAt.END
            }
            val whole = TextView(activity, null, 0, R.style.Note).apply {
                setText(R.string.store_read_all)
                setTextColor(activity.themed(R.attr.accent))
                setPadding(0, px(8), 0, 0)
                visibility = View.GONE
            }
            val block = LinearLayout(activity).apply {
                orientation = LinearLayout.VERTICAL
                setBackgroundResource(R.drawable.bg_panel)
                setPadding(px(14), px(10), px(14), px(10))
                addView(mark)
                addView(words)
                addView(whole, -2, -2)
                setOnClickListener {
                    val open = words.maxLines == SHORT
                    words.maxLines = if (open) Int.MAX_VALUE else SHORT
                    whole.setText(if (open) R.string.store_less else R.string.store_read_all)
                }
                isFocusable = false
                isClickable = false
            }
            // Only a review that does not fit is one to open.
            words.addOnLayoutChangeListener { _, _, _, _, _, _, _, _, _ ->
                val laid = words.layout ?: return@addOnLayoutChangeListener
                val cut = laid.lineCount > 0 && laid.getEllipsisCount(laid.lineCount - 1) > 0
                if (!cut || block.isClickable) return@addOnLayoutChangeListener
                words.post {
                    whole.visibility = View.VISIBLE
                    block.isClickable = true
                    block.isFocusable = true
                }
            }
            group.addView(block, LinearLayout.LayoutParams(-1, -2).apply { bottomMargin = group.px(8) })
        }
        val all = Button(activity, null, 0, R.style.Secondary).apply {
            setText(R.string.game_all_reviews)
            setOnClickListener { page.site("${SteamPage.COMMUNITY}/app/$appId/reviews/") }
        }
        group.addView(all, LinearLayout.LayoutParams(-2, group.px(36)).apply { gravity = android.view.Gravity.CENTER_HORIZONTAL })
    }

    private fun facts(game: Product) {
        val group = part<LinearLayout>(R.id.product_facts)
        group.removeAllViews()
        val facts = listOf<Pair<Int, CharSequence>>(
            // The store marks which of them are spoken, and says so under the list, in the language asked in.
            R.string.game_languages to Html.fromHtml(game.languages, Html.FROM_HTML_MODE_COMPACT).trim(),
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
        val discuss = Button(page.activity, null, 0, R.style.Secondary).apply {
            setText(R.string.game_discuss)
            setOnClickListener { page.site("${SteamPage.COMMUNITY}/app/$appId/", product?.item?.name) }
        }
        links.addView(discuss, LinearLayout.LayoutParams(-2, links.px(36)).apply {
            topMargin = links.px(10)
            gravity = android.view.Gravity.CENTER_HORIZONTAL
        })
        // All of the above is the page already, so the website's is a small link at the very end.
        val site = TextView(page.activity, null, 0, R.style.Note).apply {
            setText(R.string.game_full_page)
            setTextColor(page.activity.themed(R.attr.accent))
            setBackgroundResource(R.drawable.bg_row)
            gravity = android.view.Gravity.CENTER
            isFocusable = true
            setOnClickListener { page.site("${SteamPage.STORE}/app/$appId/", product?.item?.name) }
        }
        links.addView(site, LinearLayout.LayoutParams(-1, links.px(44)).apply { topMargin = links.px(6) })
    }

    /** The game's address, to any app of the phone or to a friend in Steam's chat. */
    private fun shares(item: Item) {
        val activity = page.activity
        val link = "${SteamPage.STORE}/app/$appId/"
        // One button for both ways, which two look-alike pictures did not tell apart.
        part<View>(R.id.product_share).setOnClickListener {
            val ways = listOf(R.string.store_send_friend, R.string.share_apps).map(activity::getString)
            activity.choose(activity.getString(R.string.store_share), ways, -1, icons = listOf(R.drawable.ic_send, R.drawable.ic_share)) {
                if (it == 0) {
                    sendToFriend(link)
                } else {
                    val send = Intent(Intent.ACTION_SEND).setType("text/plain").putExtra(Intent.EXTRA_TEXT, link)
                    activity.startActivity(Intent.createChooser(send, item.name))
                }
            }
        }
    }

    private fun sendToFriend(link: String) {
        val activity = page.activity
        page.chat.friends { result ->
            if (activity.isDestroyed) return@friends
            result.onSuccess { roster ->
                val friends = roster.friends.sortedByDescending { it.online }
                if (friends.isEmpty()) {
                    activity.toast(R.string.store_no_friends)
                } else {
                    activity.choose(activity.getString(R.string.store_send_friend), friends.map { it.name }, -1) { index ->
                        val friend = friends[index]
                        activity.ask(activity.getString(R.string.store_send_question, friend.name), R.string.store_send) {
                            page.chat.send(Peer(friend.id), link)
                            page.talk(Peer(friend.id), friend.name)
                        }
                    }
                }
            }.onFailure(page::complain)
        }
    }

    private fun buttons() {
        val game = product ?: return
        val item = game.item
        val owned = page.mine(appId)
        // Not out, and nothing to order ahead: there is only the wishlist.
        val waiting = owned == null && game.comingSoon && (item.packageId == 0 || item.free)
        part<View>(R.id.price).visibility = if (owned != null) View.GONE else View.VISIBLE
        part<Button>(R.id.product_library).apply {
            visibility = if (owned == null) View.GONE else View.VISIBLE
            setOnClickListener { owned?.let(page.openGame) }
        }
        part<Button>(R.id.product_buy).apply {
            isEnabled = true
            visibility = if (waiting) View.GONE else View.VISIBLE
            when {
                owned != null -> install(this, owned, R.string.play)
                item.free && !item.addon && !item.device -> {
                    setText(R.string.store_play_free)
                    setOnClickListener { claim(this, appId, item.name, item.image) }
                }
                else -> buy(this, item)
            }
        }
        part<Button>(R.id.product_demo).apply {
            val demo = game.demo
            isEnabled = true
            visibility = if (demo == null || owned != null) View.GONE else View.VISIBLE
            val had = demo?.let { page.mine(it) }
            if (had != null) {
                install(this, had, R.string.store_demo_play)
            } else {
                setText(R.string.store_demo)
                setOnClickListener { demo?.let { claim(this, it, "${item.name} Demo", item.image) } }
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
                    }.onFailure(page::complain)
                }
            }
        }
        part<View>(R.id.product_editions_box).visibility =
            if (owned != null || editionButtons.isEmpty()) View.GONE else View.VISIBLE
        for ((button, option) in editionButtons) {
            button.isEnabled = true
            basket(button, option.id, option.bundle) { page.site("${SteamPage.STORE}/app/$appId/#game_area_purchase", item.name) }
        }
    }

    /** Adds a free game or a demo to the account and begins to fetch it. */
    private fun claim(button: Button, id: Int, name: String, image: String?) {
        button.isEnabled = false
        button.setText(R.string.store_adding)
        page.ask({
            page.api.claim(id)
            // A demo has a name of its own.
            val known = runCatching { page.api.items(listOf(id)).firstOrNull() }.getOrNull()
            Game(id, known?.name ?: name, 0, 0, header = known?.image ?: image)
        }) { result ->
            result.onSuccess {
                Claimed.add(page.activity, page.session.steamId, it)
                buttons()
                page.download(it)
            }.onFailure {
                buttons()
                page.complain(it)
            }
        }
    }

    /** A game of one's own is played or fetched from here; [play] is what the first is called. */
    private fun install(button: Button, game: Game, play: Int) {
        val going = Downloads.current?.takeIf { it.appId == game.appId }
        val (words, act) = when {
            going?.running == true -> R.string.product_downloading to page.openGame
            going == null && Games.installed(page.activity, game.appId) -> play to page.play
            Games.partial(page.activity, game.appId) -> R.string.resume to page.download
            else -> R.string.download to page.download
        }
        button.setText(words)
        button.setOnClickListener { act(game) }
    }

    /** Buying starts here: one press puts it in the cart. Paying is Steam's own page. */
    private fun buy(button: Button, item: Item) {
        val site = { page.site("${SteamPage.STORE}/app/$appId/#game_area_purchase", item.name) }
        // Nothing the store names to put in the cart.
        if (item.packageId == 0) {
            button.setText(R.string.store_buy)
            button.setOnClickListener { site() }
        } else {
            basket(button, item.packageId, false, site)
        }
    }

    private fun basket(button: Button, id: Int, bundle: Boolean, site: () -> Unit) {
        if (id in page.cart) {
            button.setText(R.string.cart_open)
            button.setOnClickListener { page.cartPage() }
            return
        }
        button.setText(R.string.cart_add)
        button.setOnClickListener {
            button.isEnabled = false
            page.ask({ page.api.addToCart(id, bundle) }) { result ->
                button.isEnabled = true
                result.onSuccess {
                    page.cart = it
                    buttons()
                }.onFailure {
                    // The store's own page can still do it.
                    page.activity.toast(R.string.cart_failed)
                    site()
                }
            }
        }
    }

    private companion object {
        const val TRAILERS = 2
        const val SHORT = 6
        const val ADDONS = 8
    }
}
