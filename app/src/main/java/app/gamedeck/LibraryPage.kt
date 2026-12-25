package app.gamedeck

import android.app.Activity
import android.text.Editable
import android.text.TextWatcher
import android.view.LayoutInflater
import android.view.View
import android.view.ViewGroup
import android.widget.ArrayAdapter
import android.widget.BaseAdapter
import android.widget.EditText
import android.widget.ImageView
import android.widget.LinearLayout
import android.widget.ListPopupWindow
import android.widget.ListView
import android.widget.ProgressBar
import android.widget.TextView

/**
 * The player's games: the last one played on top, then all of them as rows of covers. Everything
 * scrolls as one, so a phone held sideways is not left with a strip of games.
 */
class LibraryPage(
    private val activity: Activity,
    private val images: Images,
    private val open: (Game) -> Unit,
    private val play: (Game) -> Unit,
    private val reload: () -> Unit,
) {
    private enum class Sort(val label: Int) { RECENT(R.string.sort_recent), NAME(R.string.sort_name), TIME(R.string.sort_time) }

    /** Which games are listed. One with nothing behind it is not offered, but for the first two. */
    private enum class Show(val label: Int) {
        ALL(R.string.filter_all),
        DOWNLOADED(R.string.filter_phone),
        UNFINISHED(R.string.filter_unfinished),
        FAVORITE(R.string.filter_favorite),
        PLAYED(R.string.filter_played),
        NEW(R.string.filter_new),
    }

    private val inflater = LayoutInflater.from(activity)
    private val list: ListView = activity.findViewById(R.id.games)
    private val search: EditText = activity.findViewById(R.id.search)
    private val top: View = inflater.inflate(R.layout.library_top, list, false)
    private val gap = list.px(8)

    private var games = emptyList<Game>()
    private var shown = emptyList<Game>()
    private var installed = Games.installed(activity)
    private var sort = Sort.RECENT
    private var showing = Show.ALL
    private var favorites = Favorites.all(activity)
    private var unfinished = emptySet<Int>()
    private var columns = LEAST_COLUMNS
    private var loading = false
    private var problem: Int? = null

    /** One item is a row of covers, or the one thing said when there are none. */
    private val rows = object : BaseAdapter() {
        override fun getCount() = if (shown.isEmpty()) 1 else (shown.size + columns - 1) / columns
        override fun getItem(position: Int) = shown.getOrNull(position * columns)
        override fun getItemId(position: Int) = getItem(position)?.appId?.toLong() ?: -1L

        // Keeps a gamepad's focus on its row while the list changes under it.
        override fun hasStableIds() = true
        override fun areAllItemsEnabled() = false
        override fun isEnabled(position: Int) = false
        override fun getViewTypeCount() = 2
        override fun getItemViewType(position: Int) = if (shown.isEmpty()) 1 else 0

        override fun getView(position: Int, recycled: View?, parent: ViewGroup): View =
            if (shown.isEmpty()) emptyView(recycled, parent) else rowView(position, recycled as? LinearLayout)
    }

    init {
        list.itemsCanFocus = true
        list.addHeaderView(top, null, false)
        list.adapter = rows
        list.addOnLayoutChangeListener { _, _, _, _, _, _, _, _, _ -> list.post(::fitColumns) }
        search.addTextChangedListener(object : TextWatcher {
            override fun beforeTextChanged(s: CharSequence?, start: Int, count: Int, after: Int) = Unit
            override fun onTextChanged(s: CharSequence?, start: Int, before: Int, count: Int) = filter()
            override fun afterTextChanged(s: Editable?) = Unit
        })
        activity.findViewById<View>(R.id.refresh).setOnClickListener { reload() }
        inTop<View>(R.id.filter).setOnClickListener { anchor ->
            val offered = Show.entries.filter { offered(it) }
            dropDown(anchor, offered.map(::counted), offered.indexOf(showing)) { limit(offered[it]) }
        }
        inTop<View>(R.id.sort).setOnClickListener { anchor ->
            dropDown(anchor, Sort.entries.map { activity.getString(it.label) }, sort.ordinal) {
                sort = Sort.entries[it]
                filter()
            }
        }
        inTop<View>(R.id.resume).setOnClickListener { last()?.let(open) }
        inTop<View>(R.id.resume_play).setOnClickListener { last()?.let(play) }
        inTop<View>(R.id.downloading).setOnClickListener {
            games.firstOrNull { it.appId == Downloads.current?.appId }?.let(open)
        }
        filter()
    }

    private fun <T : View> inTop(id: Int): T = top.findViewById(id)

    private fun last() = games.maxByOrNull { it.lastPlayed }?.takeIf { it.lastPlayed > 0 }

    /** [found] is null while the list is being asked for. */
    fun show(found: List<Game>?, loading: Boolean, problem: Int? = null) {
        this.loading = loading
        this.problem = problem
        activity.findViewById<View>(R.id.refresh).isEnabled = !loading
        if (found != null) games = found
        filter()
    }

    private fun limit(to: Show) {
        showing = to
        filter()
    }

    private fun matches(game: Game, show: Show) = when (show) {
        Show.ALL -> true
        Show.DOWNLOADED -> game.appId in installed
        Show.UNFINISHED -> game.appId in unfinished
        Show.FAVORITE -> game.appId in favorites
        Show.PLAYED -> game.minutes > 0
        Show.NEW -> game.minutes == 0
    }

    private fun count(show: Show) = games.count { matches(it, show) }

    private fun counted(show: Show) = "${activity.getString(show.label)}  ${count(show)}"

    private fun offered(show: Show) = show <= Show.DOWNLOADED || show == showing || count(show) > 0

    /** A list as wide as what was pressed, opening under it, with [now] marked in it. */
    private fun dropDown(anchor: View, words: List<String>, now: Int, chosen: (Int) -> Unit) {
        val popup = ListPopupWindow(activity)
        popup.anchorView = anchor
        popup.width = maxOf(anchor.width, anchor.px(220))
        popup.verticalOffset = anchor.px(4)
        popup.isModal = true
        popup.setBackgroundDrawable(activity.getDrawable(R.drawable.bg_dropdown))
        popup.setAdapter(object : ArrayAdapter<String>(activity, R.layout.dropdown_line, words) {
            override fun getView(position: Int, recycled: View?, parent: ViewGroup) =
                (super.getView(position, recycled, parent) as TextView).apply {
                    isActivated = position == now
                    compoundDrawablesRelative[2]?.mutate()?.alpha = if (position == now) 255 else 0
                }
        })
        popup.setOnItemClickListener { _, _, position, _ ->
            popup.dismiss()
            chosen(position)
        }
        popup.show()
        popup.listView?.apply {
            divider = null
            setSelection(now)
        }
    }

    /** Looks again at what the player may have changed on another page. */
    fun reread() {
        favorites = Favorites.all(activity)
        installed = Games.installed(activity)
        filter()
    }

    private fun filter() {
        val query = search.text.toString().trim()
        unfinished = games.map { it.appId }.filter { Games.partial(activity, it) }.toSet()
        val matching = games.filter { matches(it, showing) && it.name.contains(query, ignoreCase = true) }
        val byName = compareBy(String.CASE_INSENSITIVE_ORDER, Game::name)
        shown = when (sort) {
            Sort.RECENT -> matching.sortedWith(compareByDescending(Game::lastPlayed).then(byName))
            Sort.NAME -> matching.sortedWith(byName)
            Sort.TIME -> matching.sortedWith(compareByDescending(Game::minutes).then(byName))
        }
        // Favorites lead in every order; the rest keep it.
        shown = shown.sortedByDescending { it.appId in favorites }
        showTop(searching = query.isNotEmpty())
        rows.notifyDataSetChanged()
    }

    private fun showTop(searching: Boolean) {
        inTop<TextView>(R.id.library_problem).apply {
            // Without any games the same is said in their place.
            visibility = if (problem != null && games.isNotEmpty()) View.VISIBLE else View.GONE
            problem?.let(::setText)
        }
        inTop<View>(R.id.filters).visibility = if (games.isEmpty()) View.GONE else View.VISIBLE
        inTop<TextView>(R.id.filter_words).text = counted(showing)
        inTop<TextView>(R.id.sort_words).setText(sort.label)

        val last = last()?.takeIf { !searching && showing == Show.ALL }
        inTop<View>(R.id.resume).visibility = if (last != null) View.VISIBLE else View.GONE
        if (last != null) {
            inTop<TextView>(R.id.resume_name).text = last.name
            inTop<TextView>(R.id.resume_info).text = activity.playedAndWhen(last)
            inTop<View>(R.id.resume).contentDescription = "${activity.getString(R.string.jump_back_in)}: ${last.name}"
            inTop<View>(R.id.resume_play).visibility = if (last.appId in installed) View.VISIBLE else View.GONE
            images.header(inTop(R.id.resume_art), last)
        }
        showDownload()
    }

    private fun showDownload() {
        val download = Downloads.current?.takeIf { it.running }
        inTop<View>(R.id.downloading).visibility = if (download != null) View.VISIBLE else View.GONE
        if (download == null) return
        inTop<TextView>(R.id.downloading_name).text = download.name
        inTop<TextView>(R.id.downloading_done).text = activity.percent(download)
        inTop<ProgressBar>(R.id.downloading_bar).progress = download.permille
    }

    /** Follows what has been downloaded or deleted, without disturbing the list. */
    fun downloadsChanged() {
        val now = Games.installed(activity)
        if (now != installed) {
            installed = now
            filter()
            return
        }
        showDownload()
        for (i in 0 until list.childCount) {
            val row = list.getChildAt(i) as? LinearLayout ?: continue
            for (j in 0 until row.childCount) {
                val tile = row.getChildAt(j) as? PosterLayout ?: continue
                (tile.tag as? Game)?.let { showState(tile, it) }
            }
        }
    }

    private fun showState(tile: View, game: Game) {
        val download = Downloads.current?.takeIf { it.appId == game.appId }
        val badge = tile.findViewById<ImageView>(R.id.badge)
        val icon = when {
            download?.running == true -> R.drawable.ic_download
            download != null -> R.drawable.ic_pause
            game.appId in installed -> R.drawable.ic_check
            else -> 0
        }
        badge.visibility = if (icon == 0) View.GONE else View.VISIBLE
        if (icon != 0) badge.setImageResource(icon)
        tile.findViewById<ProgressBar>(R.id.tile_bar).apply {
            visibility = if (download != null && download.total > 0) View.VISIBLE else View.GONE
            progress = download?.permille ?: 0
        }
        tile.stateDescription = when {
            download?.running == true -> activity.getString(R.string.downloads)
            download != null -> activity.getString(R.string.download_paused)
            game.appId in installed -> activity.getString(R.string.download_done)
            else -> null
        }
    }

    private fun fitColumns() {
        val width = list.width - list.paddingLeft - list.paddingRight
        if (width <= 0) return
        val fitting = ((width + gap) / (list.px(COVER_WIDTH) + gap)).coerceAtLeast(LEAST_COLUMNS)
        if (fitting == columns) return
        // The same games stay on screen when the phone is turned.
        val first = (list.firstVisiblePosition - 1).coerceAtLeast(0) * columns
        columns = fitting
        rows.notifyDataSetChanged()
        if (first > 0) list.setSelection(first / columns + 1)
    }

    private fun rowView(position: Int, recycled: LinearLayout?): View {
        val row = recycled?.takeIf { it.childCount == columns } ?: LinearLayout(activity).also { row ->
            row.setPadding(0, 0, 0, gap)
            repeat(columns) {
                val tile = inflater.inflate(R.layout.item_game, row, false)
                if (it > 0) (tile.layoutParams as LinearLayout.LayoutParams).marginStart = gap
                row.addView(tile)
            }
        }
        for (i in 0 until columns) {
            val tile = row.getChildAt(i)
            val game = shown.getOrNull(position * columns + i)
            tile.tag = game
            tile.visibility = if (game == null) View.INVISIBLE else View.VISIBLE
            if (game == null) continue
            tile.findViewById<TextView>(R.id.name).text = game.name
            val favorite = game.appId in favorites
            tile.findViewById<View>(R.id.star).visibility = if (favorite) View.VISIBLE else View.GONE
            tile.contentDescription = if (favorite) "${game.name}, ${activity.getString(R.string.favorite)}" else game.name
            tile.setOnClickListener { open(game) }
            images.cover(tile.findViewById(R.id.art), game)
            showState(tile, game)
        }
        return row
    }

    private fun emptyView(recycled: View?, parent: ViewGroup): View {
        val view = recycled ?: inflater.inflate(R.layout.library_empty, parent, false)
        val waiting = games.isEmpty() && loading
        val failed = games.isEmpty() && problem != null
        view.findViewById<View>(R.id.empty_busy).visibility = if (waiting) View.VISIBLE else View.GONE
        view.findViewById<ImageView>(R.id.empty_icon).apply {
            visibility = if (waiting) View.GONE else View.VISIBLE
            setImageResource(if (failed) R.drawable.ic_warning else if (games.isEmpty()) R.drawable.ic_library else R.drawable.ic_search)
        }
        view.findViewById<TextView>(R.id.empty_text).setText(
            when {
                waiting -> R.string.library_loading
                failed -> problem!!
                games.isEmpty() -> R.string.library_empty
                showing == Show.DOWNLOADED && installed.isEmpty() -> R.string.none_on_phone
                else -> R.string.nothing_found
            },
        )
        view.findViewById<View>(R.id.empty_retry).apply {
            visibility = if (failed && !waiting) View.VISIBLE else View.GONE
            setOnClickListener { reload() }
        }
        return view
    }

    private companion object {
        const val LEAST_COLUMNS = 3
        const val COVER_WIDTH = 108
    }
}
