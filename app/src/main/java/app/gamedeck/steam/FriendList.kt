package app.gamedeck.steam

import android.Manifest
import android.app.Activity
import android.app.AlertDialog
import android.content.res.ColorStateList
import android.os.Build
import android.text.Editable
import android.text.TextWatcher
import android.text.format.DateUtils
import android.view.View
import android.view.ViewGroup
import android.widget.BaseAdapter
import android.widget.Button
import android.widget.EditText
import android.widget.FrameLayout
import android.widget.ImageButton
import android.widget.ImageView
import android.widget.LinearLayout
import android.widget.ListView
import android.widget.TextView
import app.gamedeck.Images
import app.gamedeck.Profile
import app.gamedeck.R
import app.gamedeck.Rows
import app.gamedeck.ask
import app.gamedeck.choose
import app.gamedeck.px
import app.gamedeck.showFullscreen
import app.gamedeck.themed
import app.gamedeck.toast

/** What the list of friends needs of whoever shows it: the app, or a game. */
interface FriendsHost {
    val activity: Activity
    val images: Images

    fun talk(peer: Peer, name: String)

    /** One of Steam's web pages. */
    fun site(address: String, title: String)

    fun call(friend: Long, name: String)

    /** Test builds show the chat with no account. */
    val signedOut: Boolean get() = false

    /** False where Steam's own chat, for voice and group chats, cannot be had. */
    val voicePage: Boolean get() = true

    fun chatPage(group: String? = null) {}

    fun describe(error: Throwable): Int = steamError(error)

    /** Further settings of whoever shows the list, behind the same button as the chat's own. */
    fun settings(rows: Rows) {}
}

/**
 * The friends and groups: those lately talked with first, then by what they are doing, with a search;
 * what concerns the whole chat is behind one button.
 */
class FriendList(private val host: FriendsHost, private val chat: Talks) {
    /** A line of the list: the name of a part of it, the requests that wait, a friend or a group. */
    private class Entry(val part: Int = 0, val requests: Int = 0, val friend: Friend? = null, val group: Group? = null) {
        val kind get() = if (part != 0) TITLE else if (requests != 0) REQUESTS else ROW
    }

    private val activity = host.activity
    private val list = ListView(activity).apply {
        divider = null
        // The system's own mark of what is pressed is a sharp box; the rows have their own.
        setSelector(R.drawable.bg_row)
    }
    private val search = EditText(activity).apply {
        setHint(R.string.chat_search)
        setSingleLine()
        setBackgroundResource(R.drawable.bg_field)
        setPadding(px(16), 0, px(16), 0)
        setTextColor(context.themed(R.attr.text))
        setHintTextColor(context.themed(R.attr.textMuted))
        textSize = 15f
        importantForAutofill = View.IMPORTANT_FOR_AUTOFILL_NO
    }
    private val settings = ImageButton(activity, null, 0, R.style.Round).apply {
        setImageResource(R.drawable.ic_settings)
        contentDescription = activity.getString(R.string.chat_settings)
        setOnClickListener { gear() }
    }
    private val link = Button(activity, null, 0, R.style.Secondary).apply {
        textSize = 13f
        setTextColor(activity.getColor(R.color.caution))
        visibility = View.GONE
        setOnClickListener { load() }
    }
    private val panel = Panel(activity, list, false, { !list.canScrollList(-1) }, ::load)

    val view: View = LinearLayout(activity).apply {
        orientation = LinearLayout.VERTICAL
        val top = LinearLayout(activity).apply {
            gravity = android.view.Gravity.CENTER_VERTICAL
            addView(search, LinearLayout.LayoutParams(0, px(44), 1f).apply { marginEnd = px(8) })
            addView(settings, LinearLayout.LayoutParams(px(44), px(44)))
        }
        addView(top, LinearLayout.LayoutParams(-1, -2).apply { setMargins(px(12), px(8), px(12), px(4)) })
        addView(link, LinearLayout.LayoutParams(-2, px(36)).apply { gravity = android.view.Gravity.CENTER_HORIZONTAL })
        addView(panel.view, LinearLayout.LayoutParams(-1, 0, 1f))
    }

    private var roster = Roster(emptyList(), emptyList(), 0)
    private var entries = emptyList<Entry>()
    private var asking = false
    private var again = false
    private var failed = false
    private val later = Runnable { load() }

    private val adapter = object : BaseAdapter() {
        override fun getCount() = entries.size
        override fun getItem(position: Int) = entries[position]
        override fun getItemId(position: Int) = position.toLong()
        override fun getViewTypeCount() = 3
        override fun getItemViewType(position: Int) = entries[position].kind
        override fun areAllItemsEnabled() = false
        override fun isEnabled(position: Int) = entries[position].kind == ROW

        override fun getView(position: Int, recycled: View?, parent: ViewGroup): View {
            val entry = entries[position]
            return when (entry.kind) {
                TITLE -> (recycled as TextView? ?: TextView(activity, null, 0, R.style.Note).apply {
                    setPadding(px(16), px(14), px(16), px(4))
                    isAccessibilityHeading = true
                }).apply { setText(entry.part) }
                REQUESTS -> {
                    val frame = recycled as FrameLayout? ?: FrameLayout(activity).apply {
                        setPadding(px(16), px(4), px(16), px(4))
                        addView(Button(activity, null, 0, R.style.Secondary), FrameLayout.LayoutParams(-2, px(36), android.view.Gravity.CENTER_HORIZONTAL))
                    }
                    (frame.getChildAt(0) as Button).apply {
                        text = "${activity.getString(R.string.steam_requests)} · ${entry.requests}"
                        setOnClickListener {
                            host.site("${SteamPage.COMMUNITY}/my/friends/pending", activity.getString(R.string.steam_requests))
                        }
                    }
                    frame
                }
                else -> (recycled ?: activity.layoutInflater.inflate(R.layout.item_friend, parent, false)).also { row ->
                    entry.friend?.let { show(row, it) }
                    entry.group?.let { show(row, it) }
                }
            }
        }
    }

    init {
        list.adapter = adapter
        list.setOnItemClickListener { _, _, position, _ ->
            val entry = entries.getOrNull(position) ?: return@setOnItemClickListener
            entry.friend?.let { host.talk(Peer(it.id), it.name) }
            entry.group?.let(::open)
        }
        list.setOnItemLongClickListener { _, _, position, _ ->
            val friend = entries.getOrNull(position)?.friend
            friend?.let(::menu)
            friend != null
        }
        search.addTextChangedListener(object : TextWatcher {
            override fun beforeTextChanged(text: CharSequence, start: Int, count: Int, after: Int) {}
            override fun onTextChanged(text: CharSequence, start: Int, before: Int, count: Int) = arrange()
            override fun afterTextChanged(text: Editable) {}
        })
    }

    fun shown() {
        if (ChatAlerts.enabled(activity)) permit()
        load()
    }

    fun hidden() {
        view.removeCallbacks(later)
    }

    fun top() = list.smoothScrollToPosition(0)

    /** Steam tells of one friend at a time, so what has changed is gathered for a moment. */
    fun changed() {
        banner()
        view.removeCallbacks(later)
        view.postDelayed(later, 600)
    }

    /** Android 13 asks before it lets anything be shown; once, unless the switch is turned again. */
    private fun permit() {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.TIRAMISU || ChatAlerts.allowed(activity) || host.signedOut) return
        activity.requestPermissions(arrayOf(Manifest.permission.POST_NOTIFICATIONS), ChatWatch.ASKED)
    }

    private fun load() {
        if (asking) {
            again = true
            return
        }
        asking = true
        if (!panel.filled) panel.busy()
        chat.friends { result ->
            asking = false
            result.onSuccess {
                roster = it
                failed = false
                panel.ready()
                arrange()
            }.onFailure {
                // The list that is left standing is from before.
                failed = panel.filled
                panel.failed(host.describe(it))
            }
            banner()
            if (again) {
                again = false
                changed()
            }
        }
    }

    private fun banner() {
        val words = when {
            failed -> R.string.chat_no_link
            !chat.linked -> R.string.chat_connecting
            else -> null
        }
        link.visibility = if (words == null) View.GONE else View.VISIBLE
        if (words != null) link.setText(words)
    }

    /** The latest conversations first, then those who play, are about and are away, leaving what is searched for. */
    private fun arrange() {
        val sought = search.text.toString().trim()
        fun wanted(name: String) = sought.isEmpty() || name.contains(sought, ignoreCase = true)
        val friends = roster.friends.filter { wanted(it.name) }
        val groups = roster.groups.filter { wanted(it.name) }
        val since = System.currentTimeMillis() / 1000 - LATELY
        val latest = if (sought.isNotEmpty()) emptyList() else friends
            .filter { it.unread > 0 || it.lastTime > since }
            .sortedWith(compareByDescending<Friend> { it.unread > 0 }.thenByDescending { it.lastTime })
            .filterIndexed { index, friend -> friend.unread > 0 || index < RECENT }
        val waiting = if (sought.isNotEmpty()) emptyList() else groups.filter { it.unread > 0 }
        val above = latest.mapTo(HashSet()) { it.id }
        val rest = friends.filter { it.id !in above }
        val next = mutableListOf<Entry>()
        fun part(title: Int, lines: List<Entry>) {
            if (lines.isEmpty()) return
            next += Entry(title)
            next += lines
        }
        if (roster.requests > 0 && sought.isEmpty()) next += Entry(requests = roster.requests)
        part(R.string.chat_recent, waiting.map { Entry(group = it) } + latest.map { Entry(friend = it) })
        part(R.string.chat_section_playing, rest.filter { it.game != null }.map { Entry(friend = it) })
        part(R.string.chat_online, rest.filter { it.game == null && it.online }.map { Entry(friend = it) })
        part(R.string.chat_section_groups, groups.filter { it !in waiting }.map { Entry(group = it) })
        part(R.string.chat_offline, rest.filter { it.game == null && !it.online }.map { Entry(friend = it) })
        if (friends.isEmpty() && groups.isEmpty()) next += Entry(if (sought.isEmpty()) R.string.chat_empty else R.string.chat_not_found)
        entries = next
        adapter.notifyDataSetChanged()
    }

    private fun name(status: Status) = when (status) {
        Status.ONLINE -> R.string.chat_online
        Status.AWAY -> R.string.chat_away
        Status.INVISIBLE -> R.string.chat_invisible
    }

    private fun gear() {
        val choices = mutableListOf(
            Choice(R.drawable.ic_person, R.string.chat_status, value = { activity.getString(name(chat.status)) }) { chooseStatus() },
            Choice(R.drawable.ic_add_person, R.string.steam_add_friend) {
                host.site("${SteamPage.COMMUNITY}/my/friends/add", activity.getString(R.string.steam_add_friend))
            },
        )
        // What Steam's chat does and the screens here do not.
        if (host.voicePage) choices += Choice(R.drawable.ic_call, R.string.steam_voice) { host.chatPage() }
        activity.actions(activity.getString(R.string.chat_settings), choices) { rows ->
            rows.toggle(R.drawable.ic_bell, R.string.chat_notify, R.string.chat_notify_note, on = { ChatAlerts.enabled(activity) }) {
                ChatAlerts.enable(activity, it)
                if (it) {
                    permit()
                    if (!host.signedOut) ChatWatch.start(activity)
                } else {
                    ChatWatch.stop(activity)
                }
            }
            rows.toggle(R.drawable.ic_text, R.string.chat_mentions, on = { ChatAlerts.mentionsEnabled(activity) }) {
                ChatAlerts.enableMentions(activity, it)
            }
            host.settings(rows)
        }
    }

    private fun chooseStatus() {
        val all = Status.entries
        activity.choose(activity.getString(R.string.chat_status), all.map { activity.getString(name(it)) }, all.indexOf(chat.status)) {
            chat.status = all[it]
        }
    }

    private fun open(group: Group) {
        fun enter(room: Room) = host.talk(
            Peer(group.id, room.id),
            if (room.name.isEmpty()) group.name else "${group.name} · ${room.name}",
        )
        when (group.rooms.size) {
            0 -> host.chatPage(group.name)
            1 -> enter(group.rooms[0])
            else -> AlertDialog.Builder(activity)
                .setTitle(group.name)
                .setItems(group.rooms.map { it.name.ifEmpty { group.name } }.toTypedArray()) { _, which -> enter(group.rooms[which]) }
                .setNegativeButton(android.R.string.cancel, null)
                .showFullscreen()
        }
    }

    private fun menu(friend: Friend) {
        activity.actions(
            friend.name,
            listOf(
                Choice(R.drawable.ic_person, R.string.steam_profile) { host.site(Profile.address(friend.id.toString()), friend.name) },
                Choice(R.drawable.ic_call, R.string.steam_call) { host.call(friend.id, friend.name) },
                Choice(R.drawable.ic_bell, R.string.chat_notifications) {
                    ChatAlerts.muting(activity, chat, friend.id, friend.name) { adapter.notifyDataSetChanged() }
                },
                Choice(R.drawable.ic_delete, R.string.chat_remove, danger = true) { remove(friend) },
            ),
        )
    }

    private fun remove(friend: Friend) = activity.ask(activity.getString(R.string.chat_remove_ask, friend.name), R.string.chat_remove, danger = true) {
        chat.remove(friend.id) { result ->
            result.onSuccess { load() }.onFailure { activity.toast(host.describe(it)) }
        }
    }

    private fun time(time: Long) = if (time <= 0) "" else DateUtils.formatDateTime(
        activity, time * 1000,
        if (DateUtils.isToday(time * 1000)) DateUtils.FORMAT_SHOW_TIME else DateUtils.FORMAT_SHOW_DATE or DateUtils.FORMAT_ABBREV_ALL,
    )

    private fun show(row: View, friend: Friend) {
        val context = row.context
        row.findViewById<TextView>(R.id.friend_name).text = friend.name
        val said = friend.last?.ifEmpty { null }
        val doing = when {
            friend.game != null -> context.getString(R.string.chat_playing, friend.game)
            friend.away -> context.getString(R.string.chat_away)
            else -> null
        }
        row.findViewById<TextView>(R.id.friend_status).apply {
            visibility = View.VISIBLE
            text = doing ?: said ?: context.getString(if (friend.online) R.string.chat_online else R.string.chat_offline)
            setTextColor(context.themed(if (doing != null) R.attr.accent else R.attr.textMuted))
        }
        line(row, R.id.friend_last, said.takeIf { doing != null })
        row.findViewById<TextView>(R.id.friend_time).text = time(friend.lastTime)
        unread(row, friend.unread)
        row.findViewById<View>(R.id.friend_muted).visibility = if (chat.muted(friend.id)) View.VISIBLE else View.GONE
        row.alpha = if (friend.online || friend.unread > 0) 1f else 0.7f
        val avatar = row.findViewById<ImageView>(R.id.friend_avatar)
        avatar.scaleType = ImageView.ScaleType.FIT_CENTER
        avatar.imageTintList = null
        showPicture(avatar, friend.avatar, host.images, row.px(44))
    }

    private fun show(row: View, group: Group) {
        row.findViewById<TextView>(R.id.friend_name).text = group.name
        line(row, R.id.friend_status, group.last)
        row.findViewById<TextView>(R.id.friend_status).setTextColor(row.context.themed(R.attr.textMuted))
        line(row, R.id.friend_last, null)
        row.findViewById<TextView>(R.id.friend_time).text = time(group.lastTime)
        unread(row, group.unread)
        row.findViewById<View>(R.id.friend_muted).visibility = View.GONE
        row.alpha = 1f
        val avatar = row.findViewById<ImageView>(R.id.friend_avatar)
        if (group.avatar == null) {
            avatar.tag = null
            avatar.scaleType = ImageView.ScaleType.CENTER
            avatar.imageTintList = ColorStateList.valueOf(row.context.themed(R.attr.textMuted))
            avatar.setImageResource(R.drawable.ic_people)
        } else {
            avatar.scaleType = ImageView.ScaleType.FIT_CENTER
            avatar.imageTintList = null
            showPicture(avatar, group.avatar, host.images, row.px(44))
        }
    }

    private fun line(row: View, id: Int, words: String?) = row.findViewById<TextView>(id).run {
        text = words
        visibility = if (words == null) View.GONE else View.VISIBLE
    }

    private fun unread(row: View, count: Int) = row.findViewById<TextView>(R.id.friend_unread).run {
        text = count.toString()
        visibility = if (count > 0) View.VISIBLE else View.GONE
    }

    private companion object {
        const val TITLE = 0
        const val REQUESTS = 1
        const val ROW = 2

        /** How far back a conversation counts as recent, in seconds, and how many of those stand on top. */
        const val LATELY = 14 * 24 * 60 * 60L
        const val RECENT = 5
    }
}
