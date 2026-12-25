package app.gamedeck.steam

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
        list.adapter = rows
        list.setOnItemClickListener { _, _, position, _ -> page.talk(rows.items[position]) }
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
class Talk(page: SteamPage, private val friend: Friend) : Screen(page) {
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

    private fun row(view: View, message: Message) {
        val bubble: LinearLayout = view.findViewById(R.id.bubble)
        (bubble.layoutParams as LinearLayout.LayoutParams).gravity = if (message.mine) Gravity.END else Gravity.START
        bubble.setBackgroundResource(if (message.mine) R.drawable.bg_bubble_mine else R.drawable.bg_bubble)
        bubble.requestLayout()
        view.findViewById<TextView>(R.id.message_text).text = message.text
        view.findViewById<TextView>(R.id.message_time).text = DateUtils.formatDateTime(
            view.context, message.time * 1000,
            if (DateUtils.isToday(message.time * 1000)) DateUtils.FORMAT_SHOW_TIME
            else DateUtils.FORMAT_SHOW_DATE or DateUtils.FORMAT_SHOW_TIME or DateUtils.FORMAT_ABBREV_ALL,
        )
    }
}
