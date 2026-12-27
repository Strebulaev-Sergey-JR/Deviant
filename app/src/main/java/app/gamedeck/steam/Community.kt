package app.gamedeck.steam

import android.view.View
import android.view.ViewGroup
import android.widget.ArrayAdapter
import android.widget.ListPopupWindow
import android.widget.TextView
import app.gamedeck.Game
import app.gamedeck.Library
import app.gamedeck.R
import app.gamedeck.px

/** The community: what is the player's own first, and Steam's feed for everybody under it. */
class CommunityHome(page: SteamPage) : WebScreen(page, "${SteamPage.COMMUNITY}/", null) {
    private val chips = Chips(page.activity)

    /** The app's tabs say where one is: the address of the front page would be one line more. */
    override val named = false

    init {
        above(chips.view)
        for ((words, path) in listOf(R.string.steam_activity to "my/home/", R.string.steam_groups to "my/groups")) {
            val name = page.activity.getString(words)
            chips.add(name) { page.site("${SteamPage.COMMUNITY}/$path", name) }
        }
        // The hubs of the games played lately are behind one chip, not a row that runs off the screen.
        page.ask({ Library.cached(page.activity, page.session.steamId).filter { it.lastPlayed > 0 } }) { result ->
            val games = result.getOrNull().orEmpty().sortedByDescending { it.lastPlayed }.take(GAMES)
            if (games.isEmpty()) return@ask
            val chip = chips.add(page.activity.getString(R.string.games)) { hubs(it, games) }
            chip.setCompoundDrawablesRelativeWithIntrinsicBounds(0, 0, R.drawable.ic_expand, 0)
        }
    }

    private fun hubs(anchor: View, games: List<Game>) {
        val popup = ListPopupWindow(page.activity)
        popup.anchorView = anchor
        popup.width = maxOf(anchor.width, anchor.px(240))
        popup.verticalOffset = anchor.px(4)
        popup.isModal = true
        popup.setBackgroundDrawable(page.activity.getDrawable(R.drawable.bg_dropdown))
        popup.setAdapter(object : ArrayAdapter<String>(page.activity, R.layout.dropdown_line, games.map { it.name }) {
            // The line's mark is for a choice that stays; these only lead somewhere.
            override fun getView(position: Int, recycled: View?, parent: ViewGroup) =
                (super.getView(position, recycled, parent) as TextView).apply {
                    compoundDrawablesRelative[2]?.mutate()?.alpha = 0
                }
        })
        popup.setOnItemClickListener { _, _, position, _ ->
            popup.dismiss()
            val game = games[position]
            page.site("${SteamPage.COMMUNITY}/app/${game.appId}", game.name)
        }
        popup.show()
        popup.listView?.divider = null
    }

    private companion object {
        const val GAMES = 8
    }
}
