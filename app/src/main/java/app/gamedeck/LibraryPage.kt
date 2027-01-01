package app.gamedeck

import android.animation.ObjectAnimator
import android.animation.ValueAnimator
import android.app.Activity
import android.text.Editable
import android.text.TextWatcher
import android.view.Gravity
import android.view.LayoutInflater
import android.view.MotionEvent
import android.view.View
import android.view.ViewGroup
import android.view.WindowInsets
import android.view.animation.LinearInterpolator
import android.widget.ArrayAdapter
import android.widget.BaseAdapter
import android.widget.Button
import android.widget.EditText
import android.widget.ImageButton
import android.widget.ImageView
import android.widget.LinearLayout
import android.widget.ListPopupWindow
import android.widget.ListView
import android.widget.ProgressBar
import android.widget.Switch
import android.widget.TextView
import android.widget.Toast
import app.gamedeck.local.ImportJob
import app.gamedeck.local.Imports
import app.gamedeck.local.OwnRules
import app.gamedeck.stores.PlayLog
import app.gamedeck.stores.Store
import app.gamedeck.stores.StoreAccounts
import app.gamedeck.stores.StoreIds

/**
 * The player's games: the last one played and what is downloading on top, then all of them as rows
 * of covers. Everything scrolls as one, so a phone held sideways is not left with a strip of games.
 */
class LibraryPage(
    private val activity: Activity,
    private val images: Images,
    private val open: (Game) -> Unit,
    private val play: (Game) -> Unit,
    private val reload: () -> Unit,
    private val signInAgain: () -> Unit,
    add: () -> Unit,
) {
    private enum class Sort(val label: Int) {
        RECENT(R.string.sort_recent), NAME(R.string.sort_name), TIME(R.string.sort_time), STORE(R.string.sort_store)
    }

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
    private val refresh: ImageButton = activity.findViewById(R.id.refresh)
    private val spin = ObjectAnimator.ofFloat(refresh, View.ROTATION, 0f, 360f).apply {
        duration = 900
        repeatCount = ValueAnimator.INFINITE
        interpolator = LinearInterpolator()
    }

    private var games = emptyList<Game>()
    private var shown = emptyList<Game>()
    private var onPhone = Games.onPhone(activity)
    private var sort = Sort.RECENT
    private var showing = Show.ALL
    private var favorites = Favorites.all(activity)
    private var columns = LEAST_COLUMNS
    private var loading = false
    private var problem: Int? = null

    /** Whether the player asked for the list anew and has not heard how it ended. */
    private var asked = false
    private var searching = false

    /** What a store other than Steam could not be asked, in words. */
    private var storeProblem: String? = null

    /** The one store whose games are listed, or null for all. */
    private var only: Store? = null

    /** The stores that the listed games are from. */
    private var stores = emptyList<Store>()

    /** How the page was last laid out for the search and the way the phone is held. */
    private var laidOut: List<Boolean>? = null

    private var line: List<Pair<Int, String>> = emptyList()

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
        SignIn.session?.let { DownloadQueue.belongsTo(activity, it.steamId) }
        list.itemsCanFocus = true
        list.addHeaderView(top, null, false)
        list.adapter = rows
        list.addOnLayoutChangeListener { _, _, _, _, _, _, _, _, _ -> list.post(::relayout) }
        search.addTextChangedListener(object : TextWatcher {
            override fun beforeTextChanged(s: CharSequence?, start: Int, count: Int, after: Int) = Unit
            override fun onTextChanged(s: CharSequence?, start: Int, before: Int, count: Int) {
                showClear()
                filter()
            }
            override fun afterTextChanged(s: Editable?) = Unit
        })
        // The cross at the field's end empties it.
        search.setOnTouchListener { _, event ->
            val cross = search.text.isNotEmpty() && event.x >= search.width - search.px(48)
            if (cross && event.action == MotionEvent.ACTION_UP) search.text.clear()
            cross
        }
        refresh.setOnClickListener { askAnew() }
        inTop<View>(R.id.filter).setOnClickListener { anchor ->
            val offered = Show.entries.filter { offered(it) }
            dropDown(anchor, offered.map(::counted), offered.indexOf(showing)) { limit(offered[it]) }
        }
        inTop<View>(R.id.sort).setOnClickListener { anchor ->
            // By store only where there is more than one.
            val sorts = Sort.entries.filter { it != Sort.STORE || stores.size > 1 }
            dropDown(anchor, sorts.map { activity.getString(it.label) }, sorts.indexOf(sort)) {
                sort = sorts[it]
                filter()
            }
        }
        inTop<View>(R.id.resume).setOnClickListener { last()?.let(open) }
        inTop<View>(R.id.resume_play).setOnClickListener { last()?.let(play) }
        inTop<View>(R.id.downloading).setOnClickListener {
            games.firstOrNull { it.appId == Downloads.current?.appId }?.let(open)
        }
        inTop<View>(R.id.downloading_pause).setOnClickListener {
            val download = Downloads.current
            when {
                download == null -> DownloadQueue.all(activity).firstOrNull()?.let { activity.download(it.first, it.second) }
                download.running -> DownloadService.pause(activity)
                else -> activity.download(download.appId, download.name, (download.total - download.done).coerceAtLeast(0))
            }
        }
        inTop<View>(R.id.downloading_cancel).setOnClickListener {
            Downloads.current?.let { activity.askToCancelDownload(it.name) { DownloadService.cancel(activity) } }
        }
        inTop<Switch>(R.id.downloading_during_games).setOnCheckedChangeListener { _, on -> DownloadQueue.setDuringGames(activity, on) }
        inTop<View>(R.id.sign_in_again).setOnClickListener { signInAgain() }
        activity.findViewById<View>(R.id.add_game).setOnClickListener { add() }
        inTop<View>(R.id.library_retry).setOnClickListener { askAnew() }
        filter()
        // What the end of the app's process cut off goes on.
        DownloadService.resume(activity)
    }

    private fun askAnew() {
        asked = true
        reload()
    }

    /** "Back" empties the search before it leaves the page. */
    fun back(): Boolean {
        if (search.text.isEmpty()) return false
        search.text.clear()
        search.clearFocus()
        return true
    }

    private fun showClear() = search.setCompoundDrawablesRelativeWithIntrinsicBounds(
        R.drawable.ic_search, 0, if (search.text.isEmpty()) 0 else R.drawable.ic_close, 0,
    )

    /** While something is typed or looked for, only the field and what it finds are on the page. */
    private fun searchingNow() =
        search.text.isNotBlank() || search.hasFocus() && list.rootWindowInsets?.isVisible(WindowInsets.Type.ime()) == true

    private fun relayout() {
        fitColumns()
        val header = activity.findViewById<View>(R.id.header)
        val now = listOf(searchingNow(), search.parent === header, activity.resources.configuration.isPortrait, low())
        if (now != laidOut) {
            if (shown.isEmpty()) rows.notifyDataSetChanged()
            laidOut = now
            arrangeCards(now[2])
            showTop()
        }
    }

    /** Too little room for the picture above what is said, as sideways with the keyboard up. */
    private fun low() = list.height < list.px(LOW_LIST)

    /** Sideways the banner and the download stand side by side, which leaves the covers in view. */
    private fun arrangeCards(portrait: Boolean) {
        val lists = inTop<LinearLayout>(R.id.library_lists)
        lists.orientation = if (portrait) LinearLayout.VERTICAL else LinearLayout.HORIZONTAL
        for (i in 0 until lists.childCount) {
            val one = lists.getChildAt(i)
            one.layoutParams = LinearLayout.LayoutParams(if (portrait) -1 else 0, one.px(if (i == 0) 40 else 48), if (portrait) 0f else 1f).apply {
                bottomMargin = one.px(8)
                if (!portrait && i > 0) marginStart = one.px(10)
            }
        }
        val cards = inTop<LinearLayout>(R.id.library_cards)
        cards.orientation = if (portrait) LinearLayout.VERTICAL else LinearLayout.HORIZONTAL
        for (i in 0 until cards.childCount) {
            cards.getChildAt(i).layoutParams = LinearLayout.LayoutParams(if (portrait) -1 else 0, -2, if (portrait) 0f else 1f).apply {
                bottomMargin = cards.px(8)
                if (!portrait && i > 0) marginStart = cards.px(10)
            }
        }
    }

    private fun <T : View> inTop(id: Int): T = top.findViewById(id)

    private fun last() = games.maxByOrNull { it.lastPlayed }?.takeIf { it.lastPlayed > 0 }

    /** [found] is null while the list is being asked for. */
    fun show(found: List<Game>?, loading: Boolean, problem: Int? = null, storeProblem: String? = null) {
        this.loading = loading
        this.problem = problem
        if (!loading || storeProblem != null) this.storeProblem = storeProblem
        refresh.isEnabled = !loading
        if (loading) {
            if (!spin.isStarted) spin.start()
        } else {
            spin.cancel()
            refresh.rotation = 0f
            // With the saved list still on screen, a failure would otherwise pass unnoticed.
            if (asked) problem?.let { activity.toast(if (it == R.string.error_web_session) R.string.session_refused else it) }
            if (asked && problem == null) storeProblem?.let { Toast.makeText(activity, it, Toast.LENGTH_LONG).show() }
            asked = false
        }
        if (found != null) {
            games = found
            // Every connected store has its tab, also one that has no game to show.
            val connected = listOfNotNull(Store.STEAM.takeIf { SignIn.session != null }) +
                listOf(Store.EPIC, Store.GOG).filter { StoreAccounts.connected(activity, it) }
            stores = (connected + found.map { StoreIds.store(it.appId) }).distinct().sorted()
            if (only !in stores) only = null
            if (stores.size < 2 && sort == Sort.STORE) sort = Sort.RECENT
            showStores()
        }
        filter()
    }

    /** "All" and each store, where there is more than one. */
    private fun showStores() {
        val row = inTop<LinearLayout>(R.id.store_filter)
        row.removeAllViews()
        if (stores.size < 2) return
        for (one in listOf(null) + stores) {
            val segment = TextView(activity, null, 0, R.style.Segment)
            segment.text = one?.label(activity) ?: activity.getString(R.string.filter_all)
            segment.isSelected = one == only
            segment.isClickable = true
            segment.isFocusable = true
            segment.setOnClickListener {
                only = one
                for (i in 0 until row.childCount) row.getChildAt(i).isSelected = row.getChildAt(i) === it
                filter()
            }
            row.addView(segment, LinearLayout.LayoutParams(0, -1, 1f))
        }
    }

    /** Lists the games of one store only, where there is a choice of them. */
    fun only(store: Store) {
        only = store.takeIf { it in stores }
        showStores()
        filter()
    }

    private fun here(game: Game) = only == null || StoreIds.store(game.appId) == only

    private fun limit(to: Show) {
        showing = to
        filter()
    }

    private fun matches(game: Game, show: Show) = when (show) {
        Show.ALL -> true
        Show.DOWNLOADED -> game.appId in onPhone.complete
        Show.UNFINISHED -> game.appId in onPhone.partial
        Show.FAVORITE -> game.appId in favorites
        Show.PLAYED -> game.minutes > 0
        Show.NEW -> game.minutes == 0
    }

    private fun count(show: Show) = games.count { here(it) && matches(it, show) }

    private fun counted(show: Show) = "${activity.getString(show.label)}  ${count(show)}"

    private fun offered(show: Show) = show <= Show.DOWNLOADED || show == showing || count(show) > 0

    /** A list as wide as what was pressed, opening under it, with [now] marked in it. */
    private fun dropDown(anchor: View, words: List<String>, now: Int, chosen: (Int) -> Unit) {
        val popup = ListPopupWindow(activity)
        popup.anchorView = anchor
        popup.width = maxOf(anchor.width, anchor.px(220))
        popup.verticalOffset = anchor.px(4)
        popup.isModal = true
        // One opened in the right half ends where its button ends, and so keeps the page's margin.
        val at = IntArray(2).also(anchor::getLocationInWindow)
        if (at[0] + anchor.width / 2 > anchor.rootView.width / 2) popup.setDropDownGravity(Gravity.END)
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
        onPhone = Games.onPhone(activity)
        // A game of a store that keeps no times may have been played meanwhile.
        games = games.map {
            if (it.appId > 0) it else PlayLog.read(activity, it.appId).let { played -> it.copy(minutes = played.minutes, lastPlayed = played.last) }
        }
        filter()
    }

    private fun filter() {
        val query = search.text.toString().trim()
        val matching = games.filter { here(it) && matches(it, showing) && it.name.contains(query, ignoreCase = true) }
        val byName = compareBy(String.CASE_INSENSITIVE_ORDER, Game::name)
        shown = when (sort) {
            Sort.RECENT -> matching.sortedWith(compareByDescending(Game::lastPlayed).then(byName))
            Sort.NAME -> matching.sortedWith(byName)
            Sort.TIME -> matching.sortedWith(compareByDescending(Game::minutes).then(byName))
            Sort.STORE -> matching.sortedWith(compareBy<Game> { StoreIds.store(it.appId) }.then(byName))
        }
        // Favorites lead in every order; the rest keep it.
        shown = shown.sortedByDescending { it.appId in favorites }
        showTop()
        rows.notifyDataSetChanged()
    }

    private fun showTop() {
        searching = searchingNow()
        val header = activity.findViewById<ViewGroup>(R.id.header)
        // Upright the field has a row of its own, and the whole header can go.
        header.visibility = if (searching && search.parent !== header) View.GONE else View.VISIBLE
        header.getChildAt(0).visibility = if (searching) View.GONE else View.VISIBLE
        refresh.visibility = if (searching) View.GONE else View.VISIBLE
        inTop<TextView>(R.id.library_problem).apply {
            // Without any games the same is said in their place.
            visibility = if (!searching && (problem != null || storeProblem != null) && games.isNotEmpty()) View.VISIBLE else View.GONE
            // With a button under it, the warning need not say what to do.
            val steam = problem
            if (steam != null) setText(if (steam == R.string.error_web_session) R.string.session_refused else steam)
            else text = storeProblem
        }
        inTop<View>(R.id.library_retry).visibility =
            if (!searching && !loading && problem != null && problem != R.string.error_web_session && games.isNotEmpty()) View.VISIBLE else View.GONE
        inTop<View>(R.id.filters).visibility = if (searching || games.isEmpty()) View.GONE else View.VISIBLE
        inTop<View>(R.id.store_filter).visibility = if (searching || stores.size < 2) View.GONE else View.VISIBLE
        inTop<View>(R.id.library_cards).visibility = if (searching) View.GONE else View.VISIBLE
        activity.findViewById<View>(R.id.add_game).visibility = if (searching) View.GONE else View.VISIBLE
        // With the header gone the field must not stick to the screen's edge.
        activity.findViewById<View>(R.id.search_row).run {
            setPadding(paddingLeft, if (header.visibility == View.GONE) px(8) else 0, paddingRight, 0)
        }
        inTop<TextView>(R.id.filter_words).text = counted(showing)
        inTop<TextView>(R.id.sort_words).setText(sort.label)

        showBackdrop()
        val last = last()?.takeIf { showing == Show.ALL }
        inTop<View>(R.id.resume).visibility = if (last != null) View.VISIBLE else View.GONE
        if (last != null) {
            inTop<TextView>(R.id.resume_name).text = last.name
            inTop<TextView>(R.id.resume_info).text = activity.playedAndWhen(last).let {
                if (stores.size < 2) it else "${StoreIds.store(last.appId).label(activity)} · $it"
            }
            inTop<View>(R.id.resume).contentDescription = "${activity.getString(R.string.jump_back_in)}: ${last.name}"
            inTop<View>(R.id.resume_play).visibility = if (last.appId in onPhone.complete) View.VISIBLE else View.GONE
            images.header(inTop(R.id.resume_art), last)
        }
        showDownload()
    }

    /** The last game's art behind the head of the page. */
    private fun showBackdrop() {
        val view = activity.findViewById<ImageView>(R.id.library_backdrop)
        val game = last()
        if (game != null) {
            images.plain(view, Images.headerAddress(game), BACKDROP_WIDTH)
        } else {
            view.tag = null
            view.setImageDrawable(null)
        }
    }

    /** The download that goes on, waits or has stopped short, and the line behind it. */
    private fun showDownload() {
        val download = Downloads.current
        val waiting = DownloadQueue.all(activity)
        inTop<View>(R.id.sign_in_again).visibility = if (
            !searching && games.isNotEmpty() && (problem == R.string.error_web_session || download?.error == R.string.error_web_session)
        ) View.VISIBLE else View.GONE
        inTop<View>(R.id.library_warning).visibility = if (
            listOf(R.id.library_problem, R.id.library_retry, R.id.sign_in_again).any { inTop<View>(it).visibility == View.VISIBLE }
        ) View.VISIBLE else View.GONE
        val busy = download != null || waiting.isNotEmpty()
        inTop<View>(R.id.downloading).visibility = if (busy) View.VISIBLE else View.GONE
        // A short screen held upright gives the banner less room while a download takes some.
        val config = activity.resources.configuration
        val short = config.isPortrait && config.screenHeightDp < SHORT_SCREEN
        inTop<HeroLayout>(R.id.resume).run {
            if (compact != (busy && short)) {
                compact = busy && short
                requestLayout()
            }
        }
        inTop<TextView>(R.id.resume_info).maxLines = if (busy && short) 1 else 2
        showLine(waiting)
        inTop<TextView>(R.id.downloading_state).apply {
            visibility = if (download == null) View.GONE else View.VISIBLE
            if (download != null) {
                setText(
                    when {
                        download.running && download.checking -> R.string.verifying
                        download.running -> R.string.downloading
                        download.waiting -> R.string.download_waiting
                        else -> R.string.download_paused
                    },
                )
            }
        }
        inTop<TextView>(R.id.downloading_name).text = download?.name
        inTop<ImageButton>(R.id.downloading_pause).apply {
            val (icon, words) = when {
                download?.running == true -> R.drawable.ic_pause to R.string.pause
                download?.error != null -> R.drawable.ic_refresh to R.string.try_again
                else -> R.drawable.ic_download to R.string.resume
            }
            setImageResource(icon)
            contentDescription = activity.getString(words)
        }
        inTop<ProgressBar>(R.id.downloading_bar).apply {
            visibility = if (download == null) View.GONE else View.VISIBLE
            progress = download?.permille ?: 0
        }
        inTop<TextView>(R.id.downloading_done).apply {
            val error = download?.error
            text = when {
                download == null -> ""
                error == R.string.error_space -> activity.getString(error, activity.size(download.missingSpace))
                error == R.string.error_web_session -> activity.getString(R.string.session_refused)
                error != null -> activity.getString(error)
                download.total > 0 -> "${activity.progressWords(download)} · ${activity.percent(download)}"
                download.running -> activity.getString(R.string.download_preparing, StoreIds.store(download.appId).label(activity))
                else -> ""
            }
            visibility = if (text.isEmpty()) View.GONE else View.VISIBLE
        }
        inTop<View>(R.id.downloading_cancel).visibility = if (download != null) View.VISIBLE else View.GONE
        inTop<Switch>(R.id.downloading_during_games).apply {
            visibility = if (download?.running == true) View.VISIBLE else View.GONE
            isChecked = DownloadQueue.duringGames(activity)
        }
    }

    /** Made anew only when the line changes, so that a gamepad's focus stays in it while the bar moves. */
    private fun showLine(waiting: List<Pair<Int, String>>) {
        inTop<TextView>(R.id.downloading_queue).apply {
            visibility = if (waiting.isNotEmpty()) View.VISIBLE else View.GONE
            text = activity.getString(R.string.queue_more, waiting.size)
        }
        if (waiting == line) return
        line = waiting
        val column = inTop<LinearLayout>(R.id.downloading_line)
        column.removeAllViews()
        waiting.forEachIndexed { place, (appId, name) ->
            val row = inflater.inflate(R.layout.item_queue, column, false)
            row.findViewById<TextView>(R.id.queue_name).text = "${place + 1}. $name"
            row.findViewById<View>(R.id.queue_up).apply {
                visibility = if (place == 0) View.INVISIBLE else View.VISIBLE
                setOnClickListener {
                    DownloadQueue.up(activity, appId)
                    Downloads.listener?.invoke()
                }
            }
            row.findViewById<View>(R.id.queue_drop).setOnClickListener {
                DownloadQueue.remove(activity, appId)
                DownloadQueue.setCheck(activity, appId, false)
                Downloads.listener?.invoke()
            }
            column.addView(row)
        }
    }

    /** Follows what has been downloaded or deleted, without disturbing the list. */
    fun downloadsChanged() {
        val now = Games.onPhone(activity)
        if (now != onPhone) {
            onPhone = now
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

    /** The tile of the game that is being added. */
    private fun showImport(tile: View) {
        val job = ImportJob.current(activity)
        val words = when (job?.stage) {
            null -> null
            ImportJob.Stage.COPYING -> activity.getString(R.string.percent, Imports.permille / 10)
            ImportJob.Stage.FAILED -> activity.getString(R.string.not_finished)
            else -> activity.getString(R.string.own_waits)
        }
        tile.findViewById<TextView>(R.id.badge).run {
            text = words
            visibility = if (words == null) View.GONE else View.VISIBLE
            setCompoundDrawablesRelative(null, null, null, null)
        }
        tile.findViewById<ProgressBar>(R.id.tile_bar).run {
            visibility = if (job?.stage == ImportJob.Stage.COPYING && Imports.total > 0) View.VISIBLE else View.GONE
            progress = Imports.permille
        }
        tile.stateDescription = words
    }

    private fun showState(tile: View, game: Game) {
        if (game.appId == OwnRules.PENDING) return showImport(tile)
        val download = Downloads.current?.takeIf { it.appId == game.appId }
        val queued = download == null && line.any { it.first == game.appId }
        tile.findViewById<TextView>(R.id.badge).apply {
            text = when {
                download != null -> activity.getString(R.string.percent, download.permille / 10)
                queued -> activity.getString(R.string.queued)
                game.appId in onPhone.complete -> activity.getString(R.string.download_done)
                game.appId in onPhone.partial -> activity.getString(R.string.not_finished)
                else -> null
            }
            visibility = if (text.isNullOrEmpty()) View.GONE else View.VISIBLE
            // A percentage alone does not say whether it moves.
            val icon = when {
                download == null -> 0
                download.running -> R.drawable.ic_download
                else -> R.drawable.ic_pause
            }
            setCompoundDrawablesRelative(
                if (icon == 0) null else activity.getDrawable(icon)?.mutate()?.apply {
                    setBounds(0, 0, px(12), px(12))
                    setTint(currentTextColor)
                },
                null, null, null,
            )
        }
        tile.findViewById<ProgressBar>(R.id.tile_bar).apply {
            visibility = if (download != null && download.total > 0) View.VISIBLE else View.GONE
            progress = download?.permille ?: 0
        }
        tile.stateDescription = when {
            download?.running == true && download.checking -> activity.getString(R.string.verifying)
            download?.running == true -> activity.getString(R.string.downloading)
            download?.waiting == true -> activity.getString(R.string.download_waiting)
            download != null -> activity.getString(R.string.download_paused)
            queued -> activity.getString(R.string.queued)
            game.appId in onPhone.complete -> activity.getString(R.string.download_done)
            game.appId in onPhone.partial -> activity.getString(R.string.not_finished)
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
            val from = StoreIds.store(game.appId).label(activity)
            tile.findViewById<TextView>(R.id.store).run {
                text = from
                visibility = if (stores.size < 2 || only != null) View.GONE else View.VISIBLE
            }
            val favorite = game.appId in favorites
            tile.findViewById<View>(R.id.star).visibility = if (favorite) View.VISIBLE else View.GONE
            tile.contentDescription = listOfNotNull(
                game.name, activity.getString(R.string.favorite).takeIf { favorite }, from.takeIf { stores.size > 1 },
            ).joinToString()
            tile.setOnClickListener { open(game) }
            images.cover(tile.findViewById(R.id.art), game)
            showState(tile, game)
        }
        return row
    }

    private fun emptyView(recycled: View?, parent: ViewGroup): View {
        val view = recycled ?: inflater.inflate(R.layout.library_empty, parent, false)
        val waiting = games.isEmpty() && loading
        val failed = games.isEmpty() && (problem != null || storeProblem != null)
        view.findViewById<View>(R.id.empty_busy).visibility = if (waiting) View.VISIBLE else View.GONE
        view.findViewById<ImageView>(R.id.empty_icon).apply {
            visibility = if (waiting || low()) View.GONE else View.VISIBLE
            setImageResource(if (failed) R.drawable.ic_warning else if (games.isEmpty()) R.drawable.ic_library else R.drawable.ic_search)
        }
        view.findViewById<TextView>(R.id.empty_text).text = if (failed && !waiting && problem == null) {
            storeProblem
        } else {
            activity.getString(
                when {
                    waiting -> R.string.library_loading
                    failed -> problem.let { if (it == null || it == R.string.error_web_session) R.string.session_refused else it }
                    games.none(::here) -> R.string.library_empty
                    showing == Show.DOWNLOADED && onPhone.complete.isEmpty() -> R.string.none_on_phone
                    else -> R.string.nothing_found
                },
            )
        }
        val around = view.px(if (low()) 8 else 32)
        view.setPadding(0, around, 0, around)
        view.findViewById<View>(R.id.empty_retry).apply {
            visibility = if (failed && !waiting) View.VISIBLE else View.GONE
            // Trying again does not help where Steam wants a new sign-in.
            val refused = problem == R.string.error_web_session
            (this as Button).setText(if (refused) R.string.sign_in_again else R.string.try_again)
            setOnClickListener { if (refused) signInAgain() else reload() }
        }
        return view
    }

    private companion object {
        const val LEAST_COLUMNS = 3
        /** Blurred afterwards, so few pixels are enough and none of them are seen. */
        const val BACKDROP_WIDTH = 240
        const val COVER_WIDTH = 108
        const val LOW_LIST = 180
        const val SHORT_SCREEN = 720
    }
}
