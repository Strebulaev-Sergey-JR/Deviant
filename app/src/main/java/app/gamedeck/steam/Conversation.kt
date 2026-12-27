package app.gamedeck.steam

import android.app.Activity
import android.content.ClipData
import android.content.ClipboardManager
import android.content.res.ColorStateList
import android.graphics.Typeface
import android.graphics.drawable.BitmapDrawable
import android.graphics.drawable.InsetDrawable
import android.net.Uri
import android.text.Editable
import android.text.SpannableStringBuilder
import android.text.Spanned
import android.text.TextPaint
import android.text.TextUtils
import android.text.TextWatcher
import android.text.format.DateUtils
import android.text.method.LinkMovementMethod
import android.text.style.ClickableSpan
import android.text.style.DynamicDrawableSpan
import android.text.style.ForegroundColorSpan
import android.text.style.ImageSpan
import android.text.style.StrikethroughSpan
import android.text.style.StyleSpan
import android.text.style.TypefaceSpan
import android.text.style.URLSpan
import android.text.style.UnderlineSpan
import android.text.util.Linkify
import android.view.Gravity
import android.view.View
import android.view.ViewGroup
import android.view.inputmethod.EditorInfo
import android.view.inputmethod.InputMethodManager
import android.widget.AbsListView
import android.widget.EditText
import android.widget.FrameLayout
import android.widget.ImageView
import android.widget.LinearLayout
import android.widget.ListView
import android.widget.TextView
import app.gamedeck.Images
import app.gamedeck.Profile
import app.gamedeck.R
import app.gamedeck.SteamWeb
import app.gamedeck.ask
import app.gamedeck.px
import app.gamedeck.themed
import app.gamedeck.toast

/** What a conversation needs of whoever shows it: the app, or a game. */
interface ChatHost {
    val activity: Activity
    val images: Images

    /** One of Steam's web pages. */
    fun open(address: String)

    /** A game's page in the store. */
    fun product(appId: Int)

    /** False where choosing a photo would take the player out of what they are doing. */
    val photos: Boolean get() = true

    /** Lets the player choose a photo. */
    fun pickPhoto(done: (Uri) -> Unit)

    /** The name of a game of the account's. */
    fun gameName(appId: Int): String?

    /** Starts a game so that it joins the one it was told of. */
    fun join(appId: Int, connect: String)

    /** The account's games, those lately played first, to invite a friend to one of them. */
    fun games(): List<Pair<Int, String>>

    /** Puts a game's picture into [view]. */
    fun gamePicture(view: ImageView, appId: Int)
    fun describe(error: Throwable): Int

    /** The friend is no friend any more: there is nothing to stay for. */
    fun left() {}
}

/** What was written with one friend or in one group, and the line to write in. */
class Conversation(private val host: ChatHost, private val talks: Talks, val peer: Peer, name: String) {
    private val activity = host.activity
    private val content = activity.layoutInflater.inflate(R.layout.page_talk, null)
    private val list: ListView = content.findViewById(R.id.talk_messages)
    private val line: EditText = content.findViewById(R.id.talk_line)
    private val search: EditText = content.findViewById(R.id.talk_search)
    private val older: TextView = content.findViewById(R.id.talk_older)
    private val down: TextView = content.findViewById(R.id.talk_down)
    private val rows = Listed<Message>(R.layout.item_message, ::row)
    private val panel: Panel
    val view get() = content
    private val who: View = content.findViewById(R.id.talk_who)

    /** Whether who this is with stands in the bar of whoever shows the conversation. */
    private var headed = false

    /** The friend's name, or the group's, as it is known by now. */
    var name = name
        private set

    /** Hears of a name that was learnt after the conversation was opened. */
    var named: () -> Unit = {}

    /**
     * A top row of whoever shows this, with a talk_avatar and a talk_status of its own: there the friend's
     * picture and state are told then, and not in a line of their own here.
     */
    var topRow: View? = null
        set(value) {
            field = value
            who()
        }

    private var fetching = false
    private var olderFailed = false

    /** The player has stopped the search from going further back. */
    private var stopped = false
    private val nextPage = Runnable { earlier(asked = true) }

    /** A search goes back by itself, a page at a time, until Steam has no more or the player stops it. */
    private val searching get() = query.isNotEmpty() && !stopped && !olderFailed && talks.hasOlder(peer)

    /** The words of each message as a search reads them: a long history is gone through at every letter. */
    private val bodies = HashMap<String, String>()
    private var unreachable = false
    private var tight = false
    private var query = ""

    /** The player is at the newest message, and stays there whatever comes or changes size. */
    private var following = true
    private var touching = false
    private var height = 0

    /** Whether what was there has been read, so that what comes now is new. */
    private var settled = false
    private var unreadAtOpen = 0

    /** The message the new ones begin with. */
    private var divider: Any? = null
    private var unseen = 0

    /** The hidden stretches the player has looked into. */
    private val revealed = HashSet<Any>()
    private val redraw: () -> Unit = { rows.notifyDataSetChanged() }

    private val drafts = ChatAlerts.settings(activity)
    private val draft = "${Chat.DRAFT}${peer.id}_${peer.room}"

    init {
        // The pull, the skeleton and the words of a failure stand in the place of the messages only:
        // the line to write in is there all along.
        val box = content.findViewById<View>(R.id.talk_box)
        val holder = box.parent as ViewGroup
        holder.removeView(box)
        panel = Panel(activity, box, false, { !list.canScrollVertically(-1) }, ::load)
        holder.addView(panel.view, 0, FrameLayout.LayoutParams(-1, -1))

        list.adapter = rows
        list.setOnScrollListener(object : AbsListView.OnScrollListener {
            override fun onScrollStateChanged(view: AbsListView, state: Int) {
                touching = state != AbsListView.OnScrollListener.SCROLL_STATE_IDLE
                if (!touching) follow(atEnd())
            }

            override fun onScroll(view: AbsListView, first: Int, visible: Int, total: Int) {
                // A list made smaller by the keyboard has not been scrolled by anyone.
                if (view.height == height && (touching || !view.isInTouchMode)) follow(atEnd())
                if (first == 0 && total > 0 && !olderFailed && query.isEmpty()) view.post { earlier(asked = false) }
            }
        })
        list.addOnLayoutChangeListener { _, _, top, _, bottom, _, _, _, _ ->
            if (bottom - top == height) return@addOnLayoutChangeListener
            height = bottom - top
            if (following) list.post(::toEnd)
        }
        content.findViewById<View>(R.id.talk_attach).setOnClickListener { attach() }
        content.findViewById<View>(R.id.talk_faces).setOnClickListener { faces() }
        content.findViewById<View>(R.id.talk_send).setOnClickListener { write() }
        content.findViewById<View>(R.id.talk_invite).setOnClickListener { invite() }
        content.findViewById<View>(R.id.talk_link).setOnClickListener { load() }
        content.findViewById<View>(R.id.talk_search_close).setOnClickListener { closeSearch() }
        older.setOnClickListener {
            if (searching) {
                stopped = true
                content.removeCallbacks(nextPage)
                show()
            } else {
                stopped = false
                earlier(asked = true)
            }
        }
        down.setOnClickListener { toEnd() }
        search.addTextChangedListener(watcher { text ->
            query = text.trim()
            if (query.isEmpty()) stopped = false
            if (panel.filled) show()
            seek()
        })
        line.setOnEditorActionListener { _, action, _ -> (action == EditorInfo.IME_ACTION_SEND).also { if (it) write() } }
        // What was not sent last time is where it was left.
        line.setText(drafts.getString(draft, ""))
        line.setSelection(line.length())
        line.addTextChangedListener(watcher { text ->
            if (text.isBlank()) drafts.edit().remove(draft).apply()
            else {
                drafts.edit().putString(draft, text).apply()
                talks.typing(peer)
            }
        })
    }

    private fun watcher(changed: (String) -> Unit) = object : TextWatcher {
        override fun beforeTextChanged(text: CharSequence, start: Int, count: Int, after: Int) {}
        override fun onTextChanged(text: CharSequence, start: Int, before: Int, count: Int) = changed(text.toString())
        override fun afterTextChanged(text: Editable) {}
    }

    /** Who this is with, taken out of the conversation to stand in a bar: one row for all of it. */
    fun header(): View {
        headed = true
        (who.parent as ViewGroup).removeView(who)
        who.setPadding(who.px(2), 0, who.px(4), 0)
        for (id in listOf(R.id.talk_name, R.id.talk_status)) {
            who.findViewById<TextView>(id).run {
                ellipsize = TextUtils.TruncateAt.MARQUEE
                isSingleLine = true
                // Only a selected line runs along.
                isSelected = true
                visibility = View.VISIBLE
            }
        }
        who()
        return who
    }

    fun shown() {
        // Asked before the reading says there is nothing unread.
        unreadAtOpen = talks.unread(peer)
        talks.reading = peer
        talks.read(peer)
        who()
        load()
    }

    fun hidden() {
        talks.reading = null
        content.removeCallbacks(nextPage)
        activity.getSystemService(InputMethodManager::class.java).hideSoftInputFromWindow(line.windowToken, 0)
    }

    fun changed() {
        who()
        banner()
        if (panel.filled) show()
    }

    /** With a keyboard on a low screen, only what was said and the line are kept. */
    fun compact(on: Boolean) {
        if (tight == on) return
        tight = on
        who()
        strip()
    }

    /** Words that were spoken or picked, for the player to look over and send. */
    fun say(words: String) {
        if (line.text.isNotEmpty() && !line.text.endsWith(" ")) line.append(" ")
        line.append(words)
        line.setSelection(line.length())
    }

    /** True if there was a search to leave. */
    fun back(): Boolean {
        if (content.findViewById<View>(R.id.talk_search_row).visibility != View.VISIBLE) return false
        closeSearch()
        return true
    }

    /** What can be done with the friend or the group this is. */
    fun menu() {
        val choices = mutableListOf(Choice(R.drawable.ic_search, R.string.chat_search_here, done = ::openSearch))
        if (!peer.group) {
            choices.add(0, Choice(R.drawable.ic_person, R.string.steam_profile) { host.open(Profile.address(peer.id.toString())) })
            choices.add(1, Choice(R.drawable.ic_bell, R.string.chat_notifications) { ChatAlerts.muting(activity, talks, peer.id, name) {} })
            choices += Choice(R.drawable.ic_delete, R.string.chat_remove, danger = true, done = ::remove)
        }
        activity.actions(name, choices)
    }

    private fun remove() = activity.ask(activity.getString(R.string.chat_remove_ask, name), R.string.chat_remove) {
        talks.remove(peer.id) { result ->
            if (activity.isDestroyed) return@remove
            result.onSuccess { host.left() }.onFailure { activity.toast(host.describe(it)) }
        }
    }

    private fun openSearch() {
        content.findViewById<View>(R.id.talk_search_row).visibility = View.VISIBLE
        search.requestFocus()
        activity.getSystemService(InputMethodManager::class.java).showSoftInput(search, 0)
    }

    private fun closeSearch() {
        content.findViewById<View>(R.id.talk_search_row).visibility = View.GONE
        activity.getSystemService(InputMethodManager::class.java).hideSoftInputFromWindow(search.windowToken, 0)
        following = true
        search.setText("")
    }

    private fun load() {
        // What is held already is shown while it is read anew.
        if (!panel.filled && talks.talk(peer).isNotEmpty()) {
            panel.ready()
            show()
        }
        if (!panel.filled) panel.busy()
        talks.history(peer) { result ->
            result.onSuccess {
                unreachable = false
                panel.ready()
                if (unreadAtOpen > 0) {
                    divider = talks.talk(peer).filter { !it.mine }.takeLast(unreadAtOpen).firstOrNull()?.let(::key)
                    unreadAtOpen = 0
                    rows.notifyDataSetChanged()
                }
                show()
                settled = true
                seek()
            }.onFailure {
                // Old messages left standing would pass for all there is.
                unreachable = panel.filled
                panel.failed(host.describe(it))
            }
            banner()
        }
    }

    /** Scrolled to the top, or asked to: what was said before is fetched. */
    private fun earlier(asked: Boolean) {
        if (fetching || !panel.filled || !talks.hasOlder(peer)) return
        if (!asked && list.firstVisiblePosition != 0) return
        fetching = true
        olderFailed = false
        olderPill()
        talks.older(peer) { result ->
            fetching = false
            olderFailed = result.isFailure
            show()
            seek()
        }
    }

    /** The next page of a search, after a pause: Steam is not to be asked without a rest. */
    private fun seek() {
        content.removeCallbacks(nextPage)
        if (searching && talks.reading == peer) content.postDelayed(nextPage, SEARCH_PAUSE)
    }

    private fun key(message: Message): Any = Triple(message.time, message.ordinal, message.mine)

    private fun show() {
        val before = rows.items
        val all = talks.talk(peer)
        val messages = if (query.isEmpty()) all else all.filter {
            bodies.getOrPut(it.text) { Rich.of(it.text).body }.contains(query, ignoreCase = true)
        }
        val grown = messages.size - before.size
        val tail = before.lastOrNull()
        // What has come below, not what was fetched above or has changed where it stands.
        val added = if (!settled || query.isNotEmpty() || grown <= 0) emptyList() else {
            val had = before.mapTo(HashSet()) { key(it) }
            messages.takeLast(grown).filter { (tail == null || it.time >= tail.time) && key(it) !in had }
        }
        val own = added.any { it.mine }
        val others = added.filter { !it.mine }
        if (!following && !own && others.isNotEmpty()) {
            unseen += others.size
            if (divider == null) divider = key(others.first())
        }
        if (following || own) {
            if (messages != before) {
                rows.items = messages
                toEnd()
            }
        } else if (messages != before) {
            // Where the player is reading stays put.
            val first = list.firstVisiblePosition
            val anchor = before.getOrNull(first)?.let(::key)
            val top = list.getChildAt(0)?.top ?: 0
            rows.items = messages
            val at = messages.indexOfFirst { key(it) == anchor }
            if (at >= 0) list.setSelectionFromTop(at, top - list.paddingTop)
        }
        // How far a photo has got is not part of the message.
        if (messages.any { it.photo != null }) rows.notifyDataSetChanged()
        content.findViewById<TextView>(R.id.talk_none).apply {
            // Not found is not said while there is still where to look.
            visibility = if (messages.isEmpty() && !searching) View.VISIBLE else View.GONE
            setText(if (query.isEmpty()) R.string.chat_no_messages else R.string.chat_not_found)
        }
        strip()
        olderPill()
        downPill()
    }

    private fun atEnd(): Boolean {
        if (list.count == 0) return true
        val bottom = list.getChildAt(list.childCount - 1)?.bottom ?: return true
        return list.lastVisiblePosition >= list.count - 1 && bottom <= list.height - list.paddingBottom + list.px(24)
    }

    private fun follow(on: Boolean) {
        following = on
        if (on) unseen = 0
        downPill()
    }

    private fun toEnd() {
        follow(true)
        val last = rows.items.lastIndex
        if (last < 0) return
        list.setSelection(last)
        // The last message may be taller than the list.
        list.post { list.scrollListBy(list.height) }
    }

    private fun downPill() {
        down.visibility = if (following || rows.items.isEmpty()) View.GONE else View.VISIBLE
        down.text = if (unseen > 0) unseen.toString() else null
    }

    private fun olderPill() {
        val words = when {
            !panel.filled -> null
            olderFailed -> activity.getString(R.string.try_again)
            searching -> talks.talk(peer).firstOrNull()?.let { activity.getString(R.string.chat_search_progress, day(it.time)) }
            fetching -> activity.getString(R.string.chat_loading_older)
            query.isNotEmpty() && talks.hasOlder(peer) -> activity.getString(R.string.chat_search_older)
            else -> null
        }
        older.visibility = if (words == null) View.GONE else View.VISIBLE
        older.text = words
    }

    private fun banner() {
        val words = when {
            unreachable -> R.string.chat_no_link
            !talks.linked -> R.string.chat_connecting
            else -> null
        }
        content.findViewById<TextView>(R.id.talk_link).apply {
            visibility = if (words == null) View.GONE else View.VISIBLE
            if (words != null) setText(words)
        }
    }

    /** The friend's picture and what they are doing, under their name. */
    private fun who() {
        val friend = if (peer.group) null else talks.friend(peer.id)
        // In a bar it takes no room from the words, and the name is always said there.
        who.visibility = if (topRow == null && (headed || friend != null && !tight)) View.VISIBLE else View.GONE
        who.findViewById<View>(R.id.talk_face).visibility = if (friend == null) View.GONE else View.VISIBLE
        who.findViewById<TextView>(R.id.talk_status).visibility = if (friend == null) View.GONE else View.VISIBLE
        who.findViewById<TextView>(R.id.talk_name).text = friend?.name ?: name
        if (friend == null) return
        if (friend.name != name) {
            name = friend.name
            named()
        }
        val told = topRow ?: who
        val avatar = told.findViewById<ImageView>(R.id.talk_avatar)
        if (friend.avatar == null) {
            avatar.tag = null
            avatar.scaleType = ImageView.ScaleType.CENTER
            avatar.imageTintList = ColorStateList.valueOf(activity.themed(R.attr.textMuted))
            avatar.setImageResource(R.drawable.ic_person)
        } else {
            avatar.scaleType = ImageView.ScaleType.FIT_CENTER
            avatar.imageTintList = null
            showPicture(avatar, friend.avatar, host.images, avatar.px(36))
        }
        val writing = talks.writing(peer)
        told.findViewById<TextView>(R.id.talk_status).apply {
            text = when {
                writing -> activity.getString(R.string.chat_writing)
                friend.game != null -> activity.getString(R.string.chat_playing, friend.game)
                friend.away -> activity.getString(R.string.chat_away)
                friend.online -> activity.getString(R.string.chat_online)
                else -> activity.getString(R.string.chat_offline)
            }
            setTextColor(activity.themed(if (writing || friend.game != null) R.attr.accent else R.attr.textMuted))
        }
    }

    private fun strip() {
        val friend = if (peer.group) null else talks.friend(peer.id)
        val playing = friend?.game != null
        content.findViewById<View>(R.id.talk_strip).visibility = if (!playing || tight) View.GONE else View.VISIBLE
        if (friend == null || !playing) return
        content.findViewById<View>(R.id.talk_join).apply {
            val connect = friend.join
            visibility = if (connect == null || friend.appId == 0) View.GONE else View.VISIBLE
            setOnClickListener { if (connect != null) host.join(friend.appId, connect) }
        }
    }

    private fun write() {
        val text = line.text.toString().trim()
        if (text.isEmpty()) return
        closeSearchIfOpen()
        following = true
        // It stands in the conversation from now on, with how it is doing.
        line.text.clear()
        talks.send(peer, text)
    }

    private fun closeSearchIfOpen() {
        if (query.isNotEmpty()) closeSearch()
    }

    private fun attach() {
        val choices = mutableListOf(Choice(R.drawable.ic_layers, R.string.chat_sticker, done = ::sticker))
        if (host.photos) choices.add(0, Choice(R.drawable.ic_picture, R.string.chat_photo, done = ::photo))
        if (!peer.group) choices += Choice(R.drawable.ic_gamepad, R.string.chat_invite_play, done = ::invite)
        activity.actions(null, choices)
    }

    private fun photo() = host.pickPhoto { talks.photo(peer, it) }

    private fun sticker() = pickOwnSticker { talks.send(peer, stickerMessage(it)) }

    private fun pickOwnSticker(chosen: (String) -> Unit) = talks.stickers { result ->
        if (activity.isDestroyed) return@stickers
        result.onSuccess { names ->
            if (names.isEmpty()) activity.toast(R.string.chat_no_stickers)
            else pickSticker(activity, host.images, names, chosen)
        }.onFailure { activity.toast(host.describe(it)) }
    }

    private fun faces() = pickOwnFace { say(":$it:") }

    private fun pickOwnFace(chosen: (String) -> Unit) = talks.emoticons { result ->
        if (activity.isDestroyed) return@emoticons
        result.onSuccess { names ->
            if (names.isEmpty()) activity.toast(R.string.chat_no_emoticons)
            else pickFace(activity, host.images, names, chosen)
        }.onFailure { activity.toast(host.describe(it)) }
    }

    /** Into the game being played, where Steam knows how to join it; to a game of the player's choice otherwise. */
    private fun invite() = talks.invite(peer.id) { result ->
        if (activity.isDestroyed) return@invite
        result.onSuccess { sent ->
            if (sent) return@invite activity.toast(R.string.chat_invited)
            val games = host.games()
            if (games.isEmpty()) return@invite activity.toast(R.string.chat_no_game)
            pickGame(activity, games, host::gamePicture) { appId, game ->
                talks.send(peer, activity.getString(R.string.chat_lets_play, game, "${SteamPage.STORE}/app/$appId/"))
            }
        }.onFailure { activity.toast(host.describe(it)) }
    }

    /** What a long press on a message offers. */
    private fun choices(message: Message, words: String, link: String?) {
        val choices = mutableListOf<Choice>()
        when (message.delivery) {
            Delivery.SENT -> if (message.photo == null) {
                choices += Choice(R.drawable.ic_smile, R.string.chat_react) {
                    pickOwnFace { react(message, ":$it:", sticker = false, on = true) }
                }
                choices += Choice(R.drawable.ic_layers, R.string.chat_react_sticker) {
                    pickOwnSticker { react(message, it, sticker = true, on = true) }
                }
            }
            Delivery.FAILED -> {
                choices += Choice(R.drawable.ic_send, R.string.try_again) { talks.retry(peer, message) }
                choices += Choice(R.drawable.ic_delete, R.string.chat_discard, danger = true) { talks.discard(peer, message) }
            }
            Delivery.SENDING -> Unit
        }
        if (link != null) choices.add(0, Choice(R.drawable.ic_copy, R.string.chat_copy_link) { copy(link) })
        if (words.isNotEmpty()) choices.add(0, Choice(R.drawable.ic_copy, R.string.chat_copy) { copy(words) })
        if (choices.isNotEmpty()) activity.actions(null, choices)
    }

    private fun react(message: Message, name: String, sticker: Boolean, on: Boolean) =
        talks.react(peer, message, name, sticker, on) { result ->
            if (!activity.isDestroyed) result.onFailure { activity.toast(host.describe(it)) }
        }

    /** The words with their addresses made pressable: Steam's open here, the rest in the browser. */
    private fun linked(text: SpannableStringBuilder) {
        Linkify.addLinks(text, Linkify.WEB_URLS)
        for (link in text.getSpans(0, text.length, URLSpan::class.java)) {
            val address = Uri.parse(link.url.replaceFirst("http://", "https://"))
            val open = object : ClickableSpan() {
                override fun onClick(widget: View) {
                    val game = SteamPage.appOf(address)
                    when {
                        game != null -> host.product(game)
                        SteamWeb.isSteam(address) -> host.open(address.toString())
                        else -> SteamWeb.leave(activity, address)
                    }
                }
            }
            text.setSpan(open, text.getSpanStart(link), text.getSpanEnd(link), Spanned.SPAN_EXCLUSIVE_EXCLUSIVE)
            text.removeSpan(link)
        }
    }

    /** The words of a message as they are written: hidden, slanted, with faces among them. */
    private fun styled(message: Message, shown: Rich): SpannableStringBuilder {
        val text = SpannableStringBuilder(shown.body)
        linked(text)
        val muted = activity.themed(R.attr.textMuted)
        fun mark(span: Any, from: Int, to: Int) = text.setSpan(span, from, to, Spanned.SPAN_EXCLUSIVE_EXCLUSIVE)
        for (part in shown.marks) {
            when (part.style) {
                Style.BOLD -> mark(StyleSpan(Typeface.BOLD), part.start, part.end)
                Style.ITALIC -> mark(StyleSpan(Typeface.ITALIC), part.start, part.end)
                Style.UNDERLINE -> mark(UnderlineSpan(), part.start, part.end)
                Style.STRIKE -> mark(StrikethroughSpan(), part.start, part.end)
                Style.CODE -> mark(TypefaceSpan("monospace"), part.start, part.end)
                Style.MENTION -> mark(ForegroundColorSpan(activity.themed(R.attr.accent)), part.start, part.end)
                Style.QUOTE -> {
                    mark(ForegroundColorSpan(muted), part.start, part.end)
                    mark(StyleSpan(Typeface.ITALIC), part.start, part.end)
                }
                Style.SPOILER -> {
                    val id = key(message) to part.start
                    if (id in revealed) continue
                    // Written in its own colour until it is pressed.
                    val hidden = object : ClickableSpan() {
                        override fun onClick(widget: View) {
                            revealed += id
                            rows.notifyDataSetChanged()
                        }

                        override fun updateDrawState(paint: TextPaint) {
                            paint.color = muted
                            paint.bgColor = muted
                        }
                    }
                    mark(hidden, part.start, part.end)
                }
            }
        }
        for (name in shown.faces) {
            val picture = Faces.face(name, redraw) ?: continue
            val word = ":$name:"
            var at = text.indexOf(word)
            while (at >= 0) {
                val side = list.px(20)
                val face = BitmapDrawable(activity.resources, picture).apply { setBounds(0, 0, side, side) }
                mark(ImageSpan(face, DynamicDrawableSpan.ALIGN_CENTER), at, at + word.length)
                at = text.indexOf(word, at + word.length)
            }
        }
        if (shown.trade) text.insert(0, activity.getString(R.string.chat_trade) + "\n")
        return text
    }

    private fun day(time: Long): String {
        val at = time * 1000
        return when {
            DateUtils.isToday(at) -> activity.getString(R.string.chat_today)
            DateUtils.isToday(at + DateUtils.DAY_IN_MILLIS) -> activity.getString(R.string.chat_yesterday)
            else -> DateUtils.formatDateTime(activity, at, DateUtils.FORMAT_SHOW_DATE)
        }
    }

    private fun copy(text: String) {
        activity.getSystemService(ClipboardManager::class.java).setPrimaryClip(ClipData.newPlainText(name, text))
        activity.toast(R.string.chat_copied)
    }

    /** Whether [next] goes on from [one]: one person, one breath. */
    private fun together(one: Message, next: Message) =
        one.mine == next.mine && one.from == next.from && next.time - one.time <= TOGETHER && day(one.time) == day(next.time)

    private fun row(view: View, message: Message) {
        val position = rows.items.indexOfFirst { it === message }
        val previous = rows.items.getOrNull(position - 1)
        val next = rows.items.getOrNull(position + 1)
        val id = key(message)
        // Found by a search, neighbours are not what was said one after another.
        val first = previous == null || query.isNotEmpty() || divider == id || !together(previous, message)
        val last = next == null || query.isNotEmpty() || divider == key(next) || !together(message, next)
        // Messages of one breath stand closer than the rest.
        view.setPadding(view.paddingLeft, view.px(if (first) 3 else 1), view.paddingRight, view.px(if (last) 3 else 1))

        view.findViewById<TextView>(R.id.message_day).apply {
            val day = day(message.time)
            visibility = if (position == 0 || previous != null && day(previous.time) != day) View.VISIBLE else View.GONE
            text = day
        }
        view.findViewById<View>(R.id.message_new).visibility = if (divider == id) View.VISIBLE else View.GONE
        view.findViewById<TextView>(R.id.message_from).apply {
            visibility = if (!first || message.from.isNullOrEmpty()) View.GONE else View.VISIBLE
            text = message.from
        }
        val side = if (message.mine) Gravity.END else Gravity.START
        val bubble: LinearLayout = view.findViewById(R.id.bubble)
        for (part in listOf<View>(bubble, view.findViewById(R.id.message_reactions_scroll))) {
            (part.layoutParams as LinearLayout.LayoutParams).gravity = side
        }
        bubble.setBackgroundResource(if (message.mine) R.drawable.bg_bubble_mine else R.drawable.bg_bubble)
        bubble.requestLayout()

        val shown = Rich.of(message.text)
        val widest = (list.width * 4 / 5).coerceIn(list.px(220), list.px(480))
        val failed = message.delivery == Delivery.FAILED
        val own = message.photo?.let { Faces.photo(activity, it, view.px(PICTURE_HIGHEST), redraw) }
        val words = if (message.photo == null) shown.body else ""
        // The address of a picture is not written out: a long press copies it.
        val link = shown.picture?.takeIf { shown.name == null }
        // A tap sends again what failed; a long press offers the rest.
        fun pressable(part: View) {
            part.setOnClickListener(if (failed) View.OnClickListener { talks.retry(peer, message) } else null)
            part.isClickable = failed
            part.setOnLongClickListener {
                choices(message, words, link)
                true
            }
        }
        pressable(bubble)
        view.findViewById<ChatPicture>(R.id.message_picture).apply {
            visibility = if (shown.picture == null && own == null) View.GONE else View.VISIBLE
            contentDescription = if (message.photo != null) activity.getString(R.string.chat_photo) else shown.name
            arrived = null
            // Faces and stickers keep to their squares; pictures are as large as there is room for.
            this.side = if (own == null && shown.name != null) px(if (shown.small) 48 else 160) else 0
            this.widest = widest
            highest = px(PICTURE_HIGHEST)
            requestLayout()
            val across = if (this.side > 0) this.side else widest
            when {
                own != null -> {
                    tag = null
                    setImageBitmap(own)
                }
                shown.picture == null -> {
                    tag = null
                    setImageDrawable(null)
                }
                else -> {
                    host.images.plain(this, shown.picture, across)
                    // What comes later makes the row taller: the newest stays in view.
                    if ((drawable?.intrinsicWidth ?: 0) <= 0 && this.side == 0) arrived = { if (following) list.post(::toEnd) }
                }
            }
            // Faces and stickers are no pictures to look into.
            setOnClickListener(link?.let { address -> View.OnClickListener { showLarge(activity, host.images, address) } })
            isClickable = link != null
            setOnLongClickListener {
                choices(message, words, link)
                true
            }
        }
        view.findViewById<TextView>(R.id.message_text).apply {
            val written = when {
                message.photo == null -> styled(message, shown)
                // Until its own picture is read, the word for it.
                own == null -> SpannableStringBuilder(activity.getString(R.string.chat_photo))
                else -> SpannableStringBuilder()
            }
            visibility = if (written.isEmpty()) View.GONE else View.VISIBLE
            maxWidth = widest
            text = written
            movementMethod = LinkMovementMethod.getInstance()
            pressable(this)
        }
        val invite = message.invite
        view.findViewById<View>(R.id.message_invite).visibility = if (invite == null) View.GONE else View.VISIBLE
        if (invite != null) {
            val game = invite.appId.takeIf { it != 0 }?.let(host::gameName)
                ?: talks.friend(peer.id)?.takeIf { it.appId == invite.appId }?.game
            view.findViewById<TextView>(R.id.message_invite_words).apply {
                maxWidth = widest
                text = if (game == null) activity.getString(R.string.chat_invitation) else activity.getString(R.string.chat_invitation_to, game)
            }
            view.findViewById<View>(R.id.message_join).apply {
                visibility = if (message.mine || invite.appId == 0) View.GONE else View.VISIBLE
                setOnClickListener {
                    val connect = invite.connect
                    // Without a way in, the game's page is the nearest thing.
                    if (connect == null) host.product(invite.appId)
                    else activity.ask(activity.getString(R.string.chat_join_ask, name), R.string.chat_join, game) { host.join(invite.appId, connect) }
                }
            }
        }
        reactions(view, message)
        view.findViewById<TextView>(R.id.message_time).apply {
            visibility = if (last || message.delivery != Delivery.SENT) View.VISIBLE else View.GONE
            text = when (message.delivery) {
                Delivery.SENDING -> talks.progress(message)?.let { activity.getString(R.string.chat_uploading, it) }
                    ?: activity.getString(R.string.chat_sending)
                Delivery.FAILED -> activity.getString(R.string.chat_retry)
                Delivery.SENT -> DateUtils.formatDateTime(activity, message.time * 1000, DateUtils.FORMAT_SHOW_TIME)
            }
            setTextColor(if (failed) activity.getColor(R.color.danger) else activity.themed(R.attr.textMuted))
            pressable(this)
        }
    }

    /** What was put under a message, each a chip that puts the player's own there or takes it away. */
    private fun reactions(view: View, message: Message) {
        view.findViewById<View>(R.id.message_reactions_scroll).visibility =
            if (message.reactions.isEmpty()) View.GONE else View.VISIBLE
        val line = view.findViewById<LinearLayout>(R.id.message_reactions)
        line.removeAllViews()
        for (reaction in message.reactions) {
            val bare = reaction.name.trim(':')
            val chip = LinearLayout(activity).apply {
                gravity = Gravity.CENTER
                // Drawn lower than it is pressed.
                background = InsetDrawable(activity.getDrawable(R.drawable.bg_chip), 0, px(6), 0, px(6))
                setPadding(px(12), 0, px(12), 0)
                minimumWidth = px(56)
                isSelected = reaction.mine
                isFocusable = true
                contentDescription = "$bare ${reaction.count}"
                setOnClickListener { react(message, reaction.name, reaction.sticker, !reaction.mine) }
            }
            val picture = ImageView(activity)
            val address = if (reaction.sticker) Rich.of(stickerMessage(bare)).picture else Rich.face(bare)
            // A sticker is a whole drawing, and too small to make out at the size of a face.
            val side = view.px(if (reaction.sticker) 28 else 20)
            if (address != null) host.images.plain(picture, address, side)
            chip.addView(picture, LinearLayout.LayoutParams(side, side))
            chip.addView(
                TextView(activity, null, 0, R.style.Note).apply {
                    text = reaction.count.toString()
                    fontFeatureSettings = "tnum"
                },
                LinearLayout.LayoutParams(-2, -2).apply { marginStart = view.px(6) },
            )
            line.addView(chip, LinearLayout.LayoutParams(-2, view.px(44)).apply { marginEnd = view.px(4) })
        }
    }

    private companion object {
        /** Messages of one person no further apart than this, in seconds, stand together. */
        const val TOGETHER = 180L

        /** How high a picture in a message is at the most, in density points. */
        const val PICTURE_HIGHEST = 320

        /** Between one page of a search and the next, in milliseconds. */
        const val SEARCH_PAUSE = 1_000L
    }
}
