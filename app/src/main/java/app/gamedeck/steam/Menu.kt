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
    override val apart get() = true

    init {
        val store = SteamPage.STORE
        val community = SteamPage.COMMUNITY
        section(R.string.steam_friends)
        row(R.string.steam_voice) { page.chatPage() }
        web(R.string.steam_add_friend, "$community/my/friends/add")
        web(R.string.steam_requests, "$community/my/friends/pending")
        web(R.string.steam_groups, "$community/my/groups")
        section(R.string.steam_mine)
        web(R.string.steam_profile, Profile.address(page.session.steamId))
        web(R.string.steam_notifications, "$community/my/notifications")
        web(R.string.steam_inventory, "$community/my/inventory/")
        web(R.string.steam_trades, "$community/my/tradeoffers/")
        web(R.string.steam_badges, "$community/my/badges")
        web(R.string.steam_screenshots, "$community/my/screenshots/")
        web(R.string.steam_reviews, "$community/my/recommended/")
        web(R.string.steam_activity, "$community/my/home/")
        section(R.string.steam_community)
        web(R.string.steam_market, "$community/market/")
        web(R.string.steam_discussions, "$community/discussions/")
        web(R.string.steam_workshop, "$community/workshop/")
        web(R.string.steam_news, "$store/news/")
        web(R.string.steam_broadcasts, "$community/?subsection=broadcasts")
        section(R.string.steam_store)
        web(R.string.steam_points, "$store/points/shop")
        web(R.string.steam_recommended, "$store/recommended/")
        web(R.string.steam_queue, "$store/explore/")
        web(R.string.steam_charts, "$store/charts/")
        section(R.string.steam_account)
        web(R.string.steam_account_details, "$store/account/")
        web(R.string.steam_wallet, "$store/steamaccount/addfunds")
        web(R.string.steam_history, "$store/account/history/")
        web(R.string.steam_redeem, "$store/account/registerkey")
        web(R.string.steam_preferences, "$store/account/preferences/")
        web(R.string.steam_family, "$store/account/familymanagement")
        web(R.string.steam_support, "https://help.steampowered.com/")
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

    private fun web(words: Int, address: String) = row(words) { page.site(address, page.activity.getString(words)) }

    private fun row(words: Int, open: () -> Unit) {
        val into = group ?: menuGroup(rows).also { group = it }
        menuRow(into, words, open)
    }
}

/** A card of rows that lead somewhere, like those of the settings. */
internal fun menuGroup(into: LinearLayout): LinearLayout {
    val group = LayoutInflater.from(into.context).inflate(R.layout.row_group, into, false) as LinearLayout
    group.clipToOutline = true
    into.addView(group)
    return group
}

internal fun menuRow(group: LinearLayout, words: Int, open: () -> Unit) {
    val row = LayoutInflater.from(group.context).inflate(R.layout.item_menu, group, false) as TextView
    row.setText(words)
    row.setOnClickListener { open() }
    group.addView(row)
}
