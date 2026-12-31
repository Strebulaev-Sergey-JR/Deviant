package app.gamedeck.steam

import android.view.LayoutInflater
import android.view.View
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.TextView
import app.gamedeck.Profile
import app.gamedeck.R
import app.gamedeck.px

/** Everything of Steam that no tab leads to: what the website's header and menus offered. */
class Menu(page: SteamPage) : Screen(page) {
    private var group: LinearLayout? = null
    private val rows = LinearLayout(page.activity).apply {
        orientation = LinearLayout.VERTICAL
        setPadding(px(12), 0, px(12), px(16))
    }
    override val view = ScrollView(page.activity).apply { addView(rows) }
    override val title: String = page.activity.getString(R.string.steam_more)

    init {
        var under = 0
        for (entry in entries(page.session.steamId)) {
            if (entry.section != under) {
                under = entry.section
                section(under)
            }
            row(entry.words, entry.icon, web = entry.own == null) {
                val own = entry.own
                if (own != null) own(page) else page.site(entry.address, page.activity.getString(entry.words))
            }
        }
    }

    override fun top() {
        view.smoothScrollTo(0, 0)
    }

    private fun section(words: Int) {
        group = null
        rows.addView(
            TextView(page.activity, null, 0, R.style.Note).apply {
                setText(words)
                setPadding(px(4), px(16), px(4), px(6))
            },
        )
    }

    private fun row(words: Int, icon: Int, web: Boolean = false, open: () -> Unit) {
        val into = group ?: menuGroup(rows).also { group = it }
        menuRow(into, words, icon, web, open)
    }
}

/**
 * One row of the menu. [address] is where it is on Steam's website, also for what the app has a screen
 * of its [own] for. [key] is our name for the page in the snapshot of pages, see [Survey].
 */
internal class Entry(
    val key: String,
    val section: Int,
    val words: Int,
    val icon: Int,
    val address: String,
    val own: ((SteamPage) -> Unit)? = null,
)

/** Everything the menu has, in its order: the snapshot of Steam's pages walks the same list. */
internal fun entries(steamId: String): List<Entry> {
    val store = SteamPage.STORE
    val community = SteamPage.COMMUNITY
    val friends = R.string.steam_friends
    val mine = R.string.steam_mine
    val talk = R.string.steam_community
    val shop = R.string.steam_store
    val account = R.string.steam_account
    return listOf(
        Entry("chat", friends, R.string.steam_voice, R.drawable.ic_call, "$community/chat/") { it.chatPage() },
        Entry("add-friend", friends, R.string.steam_add_friend, R.drawable.ic_add_person, "$community/my/friends/add"),
        Entry("requests", friends, R.string.steam_requests, R.drawable.ic_people, "$community/my/friends/pending"),
        Entry("groups", friends, R.string.steam_groups, R.drawable.ic_people, "$community/my/groups"),
        Entry("profile", mine, R.string.steam_profile, R.drawable.ic_person, Profile.address(steamId)),
        Entry("notifications", mine, R.string.steam_notifications, R.drawable.ic_bell, "$community/my/notifications"),
        Entry("inventory", mine, R.string.steam_inventory, R.drawable.ic_cube, "$community/my/inventory/"),
        Entry("trades", mine, R.string.steam_trades, R.drawable.ic_sync, "$community/my/tradeoffers/"),
        Entry("badges", mine, R.string.steam_badges, R.drawable.ic_badge, "$community/my/badges"),
        Entry("screenshots", mine, R.string.steam_screenshots, R.drawable.ic_picture, "$community/my/screenshots/"),
        Entry("reviews", mine, R.string.steam_reviews, R.drawable.ic_text, "$community/my/recommended/"),
        Entry("activity", mine, R.string.steam_activity, R.drawable.ic_bolt, "$community/my/home/"),
        Entry("market", talk, R.string.steam_market, R.drawable.ic_cart, "$community/market/"),
        Entry("discussions", talk, R.string.steam_discussions, R.drawable.ic_chat, "$community/discussions/"),
        Entry("workshop", talk, R.string.steam_workshop, R.drawable.ic_wrench, "$community/workshop/"),
        Entry("news", talk, R.string.steam_news, R.drawable.ic_news, "$store/news/"),
        Entry("broadcasts", talk, R.string.steam_broadcasts, R.drawable.ic_broadcast, "$community/?subsection=broadcasts"),
        Entry("wishlist", shop, R.string.steam_wishlist, R.drawable.ic_star, "$store/wishlist/profiles/$steamId/") { it.wishlist() },
        Entry("points", shop, R.string.steam_points, R.drawable.ic_star, "$store/points/shop"),
        Entry("recommended", shop, R.string.steam_recommended, R.drawable.ic_check, "$store/recommended/"),
        Entry("queue", shop, R.string.steam_queue, R.drawable.ic_layers, "$store/explore/"),
        Entry("charts", shop, R.string.steam_charts, R.drawable.ic_bars, "$store/charts/"),
        Entry("account", account, R.string.steam_account_details, R.drawable.ic_person, "$store/account/"),
        Entry("wallet", account, R.string.steam_wallet, R.drawable.ic_wallet, "$store/steamaccount/addfunds"),
        Entry("history", account, R.string.steam_history, R.drawable.ic_timer, "$store/account/history/"),
        Entry("redeem", account, R.string.steam_redeem, R.drawable.ic_key, "$store/account/registerkey"),
        Entry("preferences", account, R.string.steam_preferences, R.drawable.ic_tune, "$store/account/preferences/"),
        Entry("family", account, R.string.steam_family, R.drawable.ic_people, "$store/account/familymanagement"),
        Entry("support", account, R.string.steam_support, R.drawable.ic_help, "https://help.steampowered.com/"),
    )
}

/** A card of rows that lead somewhere, like those of the settings. */
internal fun menuGroup(into: LinearLayout): LinearLayout {
    val group = LayoutInflater.from(into.context).inflate(R.layout.row_group, into, false) as LinearLayout
    group.clipToOutline = true
    into.addView(group)
    return group
}

/** A row of such a card: with a picture of what it is, and marked where it leads to Steam's website. */
internal fun menuRow(group: LinearLayout, words: Int, icon: Int = 0, web: Boolean = false, open: () -> Unit) =
    menuRow(group, group.context.getString(words), icon, web, open)

internal fun menuRow(group: LinearLayout, words: CharSequence, icon: Int = 0, web: Boolean = false, open: () -> Unit) {
    val row = LayoutInflater.from(group.context).inflate(R.layout.item_menu, group, false) as TextView
    row.text = words
    row.setCompoundDrawablesRelativeWithIntrinsicBounds(icon, 0, if (web) R.drawable.ic_site else R.drawable.ic_chevron, 0)
    row.setOnClickListener { open() }
    group.addView(row)
}
