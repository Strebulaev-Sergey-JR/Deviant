package app.gamedeck.steam

import android.content.Context
import android.os.Handler
import android.os.Looper
import app.gamedeck.Session
import app.gamedeck.SteamLink
import `in`.dragonbra.javasteam.enums.EChatEntryType
import `in`.dragonbra.javasteam.enums.EFriendRelationship
import `in`.dragonbra.javasteam.enums.EPersonaState
import `in`.dragonbra.javasteam.enums.EResult
import `in`.dragonbra.javasteam.protobufs.steamclient.SteammessagesFriendmessagesSteamclient.CFriendMessages_GetRecentMessages_Request
import `in`.dragonbra.javasteam.rpc.service.FriendMessages
import `in`.dragonbra.javasteam.steam.handlers.steamfriends.SteamFriends
import `in`.dragonbra.javasteam.steam.handlers.steamfriends.callback.FriendMsgCallback
import `in`.dragonbra.javasteam.steam.handlers.steamfriends.callback.FriendMsgEchoCallback
import `in`.dragonbra.javasteam.steam.handlers.steamfriends.callback.PersonaStateCallback
import `in`.dragonbra.javasteam.steam.handlers.steamunifiedmessages.SteamUnifiedMessages
import `in`.dragonbra.javasteam.types.SteamID
import java.io.IOException
import java.util.concurrent.ConcurrentHashMap
import java.util.concurrent.LinkedBlockingQueue
import java.util.concurrent.ThreadPoolExecutor
import java.util.concurrent.TimeUnit

class Friend(
    val id: Long,
    val name: String,
    val avatar: String?,
    val online: Boolean,
    val away: Boolean,
    val game: String?,
    val unread: Int,
)

class Message(val mine: Boolean, val text: String, val time: Long)

/** What the chat's screens need. Answers come on the main thread. */
interface Talks {
    var reading: Long
    var changed: () -> Unit
    fun friends(done: (Result<List<Friend>>) -> Unit)
    fun history(friend: Long, done: (Result<List<Message>>) -> Unit)
    fun talk(friend: Long): List<Message>
    fun read(friend: Long)
    fun unread(): Int
    fun send(friend: Long, text: String, done: (Result<Unit>) -> Unit)
    fun close()
}

/**
 * The account's friends and what is written between them and the player, over a connection of its
 * own that is open only while the chat is in use. [changed] is told on the main thread.
 */
class Chat(private val context: Context, private val session: Session) : Talks {
    private val main = Handler(Looper.getMainLooper())
    /** Its thread ends when the chat has been left alone for a while. */
    private val worker = ThreadPoolExecutor(1, 1, 30, TimeUnit.SECONDS, LinkedBlockingQueue<Runnable>()).apply {
        allowCoreThreadTimeOut(true)
    }

    @Volatile
    private var link: SteamLink? = null

    private val avatars = ConcurrentHashMap<Long, String>()
    private val unread = ConcurrentHashMap<Long, Int>()
    private val talks = ConcurrentHashMap<Long, List<Message>>()

    /** The friend whose conversation is on screen. */
    override var reading = 0L

    override var changed: () -> Unit = {}

    private fun tell() = main.post { changed() }

    /** Signs on if need be, then runs [work] away from the main thread; [done] hears how it went. */
    private fun <T> connected(work: (SteamLink) -> T, done: (Result<T>) -> Unit) {
        worker.execute {
            val result = runCatching { work(link?.takeIf { it.steam.isConnected } ?: open()) }
            main.post { done(result) }
        }
    }

    private fun open(): SteamLink {
        link?.close()
        link = null
        // What was said while there was no connection is only at Steam.
        talks.clear()
        // Not the id that downloads sign on with, so that neither pushes the other out.
        val next = SteamLink(session, SteamLink.loginId(context) xor CHAT)
        next.subscribe(PersonaStateCallback::class.java) {
            val hash = it.avatarHash
            if (hash != null && hash.any { byte -> byte.toInt() != 0 }) {
                val name = hash.joinToString("") { byte -> "%02x".format(byte) }
                avatars[it.friendId.convertToUInt64()] = "https://avatars.steamstatic.com/${name}_medium.jpg"
            }
            tell()
        }
        next.subscribe(FriendMsgCallback::class.java) {
            if (it.entryType == EChatEntryType.ChatMsg) arrived(it.sender.convertToUInt64(), Message(false, it.message.orEmpty(), now()))
        }
        // Written by the player elsewhere: on a computer, or in Steam's own app.
        next.subscribe(FriendMsgEchoCallback::class.java) {
            if (it.entryType == EChatEntryType.ChatMsg) add(it.recipient.convertToUInt64(), Message(true, it.message.orEmpty(), now()))
        }
        val friends = next.steam.getHandler(SteamFriends::class.java)!!
        // Steam tells who is about, and passes messages on, only to one who is online.
        friends.setPersonaState(EPersonaState.Online)
        link = next
        return next
    }

    private fun now() = System.currentTimeMillis() / 1000

    private fun arrived(friend: Long, message: Message) {
        if (friend != reading) unread[friend] = (unread[friend] ?: 0) + 1
        add(friend, message)
    }

    private fun add(friend: Long, message: Message) {
        // A conversation not yet opened is read from Steam whole when it is.
        talks.computeIfPresent(friend) { _, so -> so + message }
        tell()
    }

    override fun friends(done: (Result<List<Friend>>) -> Unit) = connected({ link ->
        val handler = link.steam.getHandler(SteamFriends::class.java)!!
        var waited = 0
        // The list arrives a moment after the sign-on, and the names a moment after that.
        while (handler.getFriendCount() == 0 && waited++ < 20) Thread.sleep(250)
        val ids = (0 until handler.getFriendCount()).map { handler.getFriendByIndex(it) }
            .filter { handler.getFriendRelationship(it) == EFriendRelationship.Friend }
        val nameless = ids.filter { handler.getFriendPersonaName(it).isNullOrEmpty() }
        if (nameless.isNotEmpty()) {
            handler.requestFriendInfo(nameless)
            Thread.sleep(1500)
        }
        ids.map { id ->
            val key = id.convertToUInt64()
            val state = handler.getFriendPersonaState(id)
            Friend(
                key,
                handler.getFriendPersonaName(id).orEmpty(),
                avatars[key],
                online = state != EPersonaState.Offline,
                away = state == EPersonaState.Away || state == EPersonaState.Snooze || state == EPersonaState.Busy,
                game = handler.getFriendGamePlayedName(id)?.ifEmpty { null },
                unread = unread[key] ?: 0,
            )
        }.filter { it.name.isNotEmpty() }.sortedWith(
            compareByDescending<Friend> { it.unread > 0 }
                .thenByDescending { it.game != null }
                .thenByDescending { it.online }
                .thenBy(String.CASE_INSENSITIVE_ORDER) { it.name },
        )
    }, done)

    /** What has been written with [friend], oldest first. */
    override fun history(friend: Long, done: (Result<List<Message>>) -> Unit) = connected({ link ->
        talks[friend] ?: run {
            val unified = link.steam.getHandler(SteamUnifiedMessages::class.java)!!
            val request = CFriendMessages_GetRecentMessages_Request.newBuilder()
                .setSteamid1(session.steamId.toLong())
                .setSteamid2(friend)
                .setCount(60)
                // Stickers and pictures marked as what they are.
                .setBbcodeFormat(true)
                .build()
            val reply = unified.createService(FriendMessages::class.java).getRecentMessages(request)
                .toFuture().get(20, TimeUnit.SECONDS)
            if (reply.result != EResult.OK) throw IOException("Steam result ${reply.result}")
            val mine = SteamID(session.steamId.toLong()).accountID
            val read = reply.body.messagesList
                .map { Message(it.accountid.toLong() and 0xFFFFFFFFL == mine, it.message, it.timestamp.toLong()) }
                .sortedBy { it.time }
            talks[friend] = read
            read
        }
    }, done)

    override fun talk(friend: Long): List<Message> = talks[friend].orEmpty()

    override fun read(friend: Long) {
        unread.remove(friend)
    }

    override fun unread() = unread.values.sum()

    override fun send(friend: Long, text: String, done: (Result<Unit>) -> Unit) = connected({ link ->
        link.steam.getHandler(SteamFriends::class.java)!!.sendChatMessage(SteamID(friend), EChatEntryType.ChatMsg, text)
        add(friend, Message(true, text, now()))
    }, done)

    /** Signs off, so that nothing is held while the chat is not in use. */
    override fun close() {
        worker.execute {
            link?.close()
            link = null
            talks.clear()
        }
    }

    private companion object {
        const val CHAT = 0x43484154
    }
}
