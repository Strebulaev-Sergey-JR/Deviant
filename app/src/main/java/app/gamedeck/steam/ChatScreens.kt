package app.gamedeck.steam

import android.app.Activity
import android.net.Uri
import android.view.View
import android.widget.ImageView
import app.gamedeck.Images
import app.gamedeck.Library
import app.gamedeck.px

/** The chat's front as a screen of Steam's tab. */
class Friends(page: SteamPage) : Screen(page) {
    private val list = FriendList(
        object : FriendsHost {
            override val activity: Activity get() = page.activity
            override val images: Images get() = page.images
            override val signedOut: Boolean get() = page.signedOut
            override fun talk(peer: Peer, name: String) = page.talk(peer, name)
            override fun site(address: String, title: String) = page.site(address, title)
            override fun call(friend: Long, name: String) = page.call(friend, name)
            override fun chatPage(group: String?) {
                page.chatPage(group = group)
            }
            override fun describe(error: Throwable) = page.describe(error)
        },
        page.chat,
    )
    override val view get() = list.view

    override fun shown() = list.shown()

    override fun hidden() = list.hidden()

    override fun top() {
        list.top()
    }

    fun changed() = list.changed()
}

/** The conversation as a screen of Steam's tab. */
class Talk(page: SteamPage, val peer: Peer, title: String) : Screen(page) {
    private val conversation = Conversation(
        object : ChatHost {
            override val activity: Activity get() = page.activity
            override val images: Images get() = page.images
            override fun open(address: String) = page.site(address)
            override fun product(appId: Int) = page.product(appId)
            override fun pickPhoto(done: (Uri) -> Unit) = page.asks.pick(done)
            override fun gameName(appId: Int) = page.owned(appId)?.name
            override fun join(appId: Int, connect: String) = page.join(appId, connect)
            override fun games() = Library.cached(page.activity, page.session.steamId)
                .sortedByDescending { it.lastPlayed }.map { it.appId to it.name }
            override fun gamePicture(view: ImageView, appId: Int) {
                page.owned(appId)?.let { page.images.header(view, it) }
            }
            override fun describe(error: Throwable) = page.describe(error)
            override fun left() {
                page.back()
            }
        },
        page.chat, peer, title,
    )
    override val view: View get() = conversation.view

    /** Who this is with, for the bar. */
    val header: View = conversation.header()

    /** The friend's name may be learnt only after the conversation is opened. */
    override val title: String get() = conversation.name

    init {
        conversation.named = { page.retitled(this) }
        // With a keyboard on a phone held sideways, what stands over the words would push the line off.
        conversation.view.addOnLayoutChangeListener { view, _, top, _, bottom, _, _, _, _ ->
            val low = bottom - top < view.px(260)
            view.post { conversation.compact(low) }
        }
    }

    override fun shown() = conversation.shown()

    override fun hidden() = conversation.hidden()

    override fun back() = conversation.back()

    fun changed() = conversation.changed()

    /** What the bar's button of more offers while this is on view. */
    fun menu() = conversation.menu()
}
