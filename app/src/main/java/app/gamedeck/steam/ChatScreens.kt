package app.gamedeck.steam

import android.content.ActivityNotFoundException
import android.content.Intent
import android.net.Uri
import android.text.SpannableString
import android.text.Spanned
import android.text.method.LinkMovementMethod
import android.text.style.ClickableSpan
import android.text.style.URLSpan
import android.text.util.Linkify
import android.text.format.DateUtils
import android.view.Gravity
import android.view.View
import android.view.inputmethod.EditorInfo
import android.view.inputmethod.InputMethodManager
import android.widget.EditText
import android.widget.ImageView
import android.widget.LinearLayout
import android.widget.ListView
import android.widget.TextView
import app.gamedeck.R
import app.gamedeck.SteamWeb
import app.gamedeck.px
import app.gamedeck.themed
import app.gamedeck.toast

/** The friends, those with something new first, then those who play or are about. */
class Friends(page: SteamPage) : Screen(page) {
    private val list = ListView(page.activity).apply { divider = null }
    private val rows = Listed<Friend>(R.layout.item_friend, ::row)
    private val panel = Panel(page.activity, list, false, { !list.canScrollList(-1) }, ::load)
    override val view get() = panel.view
    private var asking = false
    private var again = false
    private val later = Runnable { load() }

    init {
        list.addHeaderView(header(), null, false)
        list.adapter = rows
        list.setOnItemClickListener { _, _, position, _ -> rows.items.getOrNull(position - list.headerViewsCount)?.let(page::talk) }
    }

    /** What Steam's chat does and the list of friends does not. */
    private fun header() = LinearLayout(page.activity).apply {
        orientation = LinearLayout.VERTICAL
        setPadding(px(12), px(8), px(12), 0)
        fun row(words: Int, open: () -> Unit) {
            val row = page.activity.layoutInflater.inflate(R.layout.item_menu, this, false) as TextView
            row.setText(words)
            row.setOnClickListener { open() }
            addView(row)
        }
        row(R.string.steam_voice) { page.chatPage() }
        row(R.string.steam_add_friend) { page.site("${SteamPage.COMMUNITY}/my/friends/add", page.activity.getString(R.string.steam_add_friend)) }
    }

    override fun shown() = load()

    override fun hidden() {
        view.removeCallbacks(later)
    }

    override fun top() = list.smoothScrollToPosition(0)

    /** Steam tells of one friend at a time, so what has changed is gathered for a moment. */
    fun changed() {
        view.removeCallbacks(later)
        view.postDelayed(later, 600)
    }

    private fun load() {
        if (asking) {
            again = true
            return
        }
        asking = true
        if (!panel.filled) panel.busy()
        page.chat.friends { result ->
            asking = false
            result.onSuccess {
                rows.items = it
                if (it.isEmpty()) panel.empty(R.string.chat_empty, R.drawable.ic_people) else panel.ready()
            }.onFailure { panel.failed(page.describe(it)) }
            if (again) {
                again = false
                changed()
            }
        }
    }

    private fun row(view: View, friend: Friend) {
        val context = view.context
        view.findViewById<TextView>(R.id.friend_name).text = friend.name
        view.findViewById<TextView>(R.id.friend_status).apply {
            text = when {
                friend.game != null -> context.getString(R.string.chat_playing, friend.game)
                !friend.online -> context.getString(R.string.chat_offline)
                friend.away -> context.getString(R.string.chat_away)
                else -> context.getString(R.string.chat_online)
            }
            setTextColor(context.themed(if (friend.online) R.attr.accent else R.attr.textMuted))
        }
        view.findViewById<TextView>(R.id.friend_unread).apply {
            text = friend.unread.toString()
            visibility = if (friend.unread > 0) View.VISIBLE else View.GONE
        }
        view.alpha = if (friend.online || friend.unread > 0) 1f else 0.7f
        showPicture(view.findViewById<ImageView>(R.id.friend_avatar), friend.avatar, page.images, view.px(44))
    }
}

/** The conversation with one friend. */
class Talk(page: SteamPage, val friend: Friend) : Screen(page) {
    private val content = page.activity.layoutInflater.inflate(R.layout.page_talk, null)
    private val list: ListView = content.findViewById(R.id.talk_messages)
    private val line: EditText = content.findViewById(R.id.talk_line)
    private val send: View = content.findViewById(R.id.talk_send)
    private val rows = Listed<Message>(R.layout.item_message, ::row)
    private val panel = Panel(page.activity, content, false, { true }, ::load)
    override val view get() = panel.view
    override val title = friend.name

    init {
        list.adapter = rows
        content.findViewById<View>(R.id.talk_attach).setOnClickListener { page.chatPage(friend.id) }
        send.setOnClickListener { write() }
        line.setOnEditorActionListener { _, action, _ -> (action == EditorInfo.IME_ACTION_SEND).also { if (it) write() } }
    }

    override fun shown() {
        page.chat.reading = friend.id
        page.chat.read(friend.id)
        load()
    }

    override fun hidden() {
        page.chat.reading = 0
        page.activity.getSystemService(InputMethodManager::class.java).hideSoftInputFromWindow(line.windowToken, 0)
    }

    fun changed() {
        if (panel.filled) show(page.chat.talk(friend.id))
    }

    private fun load() {
        if (!panel.filled) panel.busy()
        page.chat.history(friend.id) { result ->
            result.onSuccess {
                panel.ready()
                show(it)
            }.onFailure { panel.failed(page.describe(it)) }
        }
    }

    private fun show(messages: List<Message>) {
        rows.items = messages
        content.findViewById<View>(R.id.talk_none).visibility = if (messages.isEmpty()) View.VISIBLE else View.GONE
    }

    private fun write() {
        val text = line.text.toString().trim()
        if (text.isEmpty() || !send.isEnabled) return
        send.isEnabled = false
        page.chat.send(friend.id, text) { result ->
            send.isEnabled = true
            // The words stay in the line until they have left.
            result.onSuccess { line.text.clear() }.onFailure { page.activity.toast(R.string.chat_not_sent) }
        }
    }

    /** The words with their addresses made pressable: Steam's open here, the rest in the browser. */
    private fun linked(words: String) = SpannableString(words).also { text ->
        Linkify.addLinks(text, Linkify.WEB_URLS)
        for (link in text.getSpans(0, text.length, URLSpan::class.java)) {
            val address = Uri.parse(link.url.replaceFirst("http://", "https://"))
            val open = object : ClickableSpan() {
                override fun onClick(widget: View) {
                    if (SteamWeb.isSteam(address)) return page.site(address.toString())
                    try {
                        page.activity.startActivity(Intent(Intent.ACTION_VIEW, address))
                    } catch (e: ActivityNotFoundException) {
                        page.activity.toast(R.string.error_steam)
                    }
                }
            }
            text.setSpan(open, text.getSpanStart(link), text.getSpanEnd(link), Spanned.SPAN_EXCLUSIVE_EXCLUSIVE)
            text.removeSpan(link)
        }
    }

    private fun row(view: View, message: Message) {
        val bubble: LinearLayout = view.findViewById(R.id.bubble)
        (bubble.layoutParams as LinearLayout.LayoutParams).gravity = if (message.mine) Gravity.END else Gravity.START
        bubble.setBackgroundResource(if (message.mine) R.drawable.bg_bubble_mine else R.drawable.bg_bubble)
        bubble.requestLayout()
        val shown = Rich.of(message.text)
        view.findViewById<ImageView>(R.id.message_picture).apply {
            visibility = if (shown.picture == null) View.GONE else View.VISIBLE
            contentDescription = shown.name
            val side = px(if (shown.small) 48 else 160)
            layoutParams = layoutParams.also { it.width = side; it.height = side }
            if (shown.picture == null) setImageDrawable(null) else page.images.plain(this, shown.picture, side)
        }
        view.findViewById<TextView>(R.id.message_text).apply {
            visibility = if (shown.text.isEmpty()) View.GONE else View.VISIBLE
            text = linked(shown.text)
            movementMethod = LinkMovementMethod.getInstance()
        }
        view.findViewById<TextView>(R.id.message_time).text = DateUtils.formatDateTime(
            view.context, message.time * 1000,
            if (DateUtils.isToday(message.time * 1000)) DateUtils.FORMAT_SHOW_TIME
            else DateUtils.FORMAT_SHOW_DATE or DateUtils.FORMAT_SHOW_TIME or DateUtils.FORMAT_ABBREV_ALL,
        )
    }
}
