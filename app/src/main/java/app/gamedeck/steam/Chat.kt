package app.gamedeck.steam

import android.app.Application
import android.content.Context
import android.net.Uri
import android.os.Handler
import android.os.Looper
import app.gamedeck.Language
import app.gamedeck.R
import app.gamedeck.Session
import app.gamedeck.SteamLink
import app.gamedeck.WebSession
import com.google.protobuf.Empty
import com.google.protobuf.GeneratedMessage
import com.google.protobuf.UnknownFieldSet
import `in`.dragonbra.javasteam.base.ClientMsgProtobuf
import `in`.dragonbra.javasteam.base.IPacketMsg
import `in`.dragonbra.javasteam.enums.EChatEntryType
import `in`.dragonbra.javasteam.enums.EClientPersonaStateFlag
import `in`.dragonbra.javasteam.enums.EFriendRelationship
import `in`.dragonbra.javasteam.enums.EMsg
import `in`.dragonbra.javasteam.enums.EPersonaState
import `in`.dragonbra.javasteam.enums.EResult
import `in`.dragonbra.javasteam.protobufs.steamclient.SteammessagesChatSteamclient.CChatRoom_AckChatMessage_Notification
import `in`.dragonbra.javasteam.protobufs.steamclient.SteammessagesChatSteamclient.CChatRoom_MessageReaction_Notification
import `in`.dragonbra.javasteam.protobufs.steamclient.SteammessagesChatSteamclient.CChatRoom_UpdateMessageReaction_Request
import `in`.dragonbra.javasteam.protobufs.steamclient.SteammessagesChatSteamclient.EChatRoomMessageReactionType
import `in`.dragonbra.javasteam.protobufs.steamclient.SteammessagesChatSteamclient.CChatRoom_GetMessageHistory_Request
import `in`.dragonbra.javasteam.protobufs.steamclient.SteammessagesChatSteamclient.CChatRoom_GetMyChatRoomGroups_Request
import `in`.dragonbra.javasteam.protobufs.steamclient.SteammessagesChatSteamclient.CChatRoom_IncomingChatMessage_Notification
import `in`.dragonbra.javasteam.protobufs.steamclient.SteammessagesChatSteamclient.CChatRoom_SendChatMessage_Request
import `in`.dragonbra.javasteam.protobufs.steamclient.SteammessagesChatSteamclient.CChatRoom_SetSessionActiveChatRoomGroups_Request
import `in`.dragonbra.javasteam.protobufs.steamclient.SteammessagesClientserver.CMsgClientInviteToGame
import `in`.dragonbra.javasteam.protobufs.steamclient.SteammessagesClientserverFriends.CMsgClientEmoticonList
import `in`.dragonbra.javasteam.protobufs.steamclient.SteammessagesClientserverFriends.CMsgClientGetEmoticonList
import `in`.dragonbra.javasteam.protobufs.steamclient.SteammessagesFriendmessagesSteamclient.CFriendMessages_AckMessage_Notification
import `in`.dragonbra.javasteam.protobufs.steamclient.SteammessagesFriendmessagesSteamclient.CFriendMessages_MessageReaction_Notification
import `in`.dragonbra.javasteam.protobufs.steamclient.SteammessagesFriendmessagesSteamclient.CFriendMessages_UpdateMessageReaction_Request
import `in`.dragonbra.javasteam.protobufs.steamclient.SteammessagesFriendmessagesSteamclient.EMessageReactionType
import `in`.dragonbra.javasteam.protobufs.steamclient.SteammessagesFriendmessagesSteamclient.CFriendMessages_GetRecentMessages_Request
import `in`.dragonbra.javasteam.protobufs.steamclient.SteammessagesFriendmessagesSteamclient.CFriendMessages_IncomingMessage_Notification
import `in`.dragonbra.javasteam.protobufs.steamclient.SteammessagesFriendmessagesSteamclient.CFriendMessages_SendMessage_Request
import `in`.dragonbra.javasteam.protobufs.steamclient.SteammessagesFriendmessagesSteamclient.CFriendsMessages_GetActiveMessageSessions_Request
import `in`.dragonbra.javasteam.rpc.service.ChatRoom
import `in`.dragonbra.javasteam.rpc.service.ChatRoomClient
import `in`.dragonbra.javasteam.rpc.service.FriendMessages
import `in`.dragonbra.javasteam.rpc.service.FriendMessagesClient
import `in`.dragonbra.javasteam.steam.handlers.ClientMsgHandler
import `in`.dragonbra.javasteam.steam.handlers.steamfriends.SteamFriends
import `in`.dragonbra.javasteam.steam.handlers.steamfriends.callback.PersonaStateCallback
import `in`.dragonbra.javasteam.steam.handlers.steamunifiedmessages.SteamUnifiedMessages
import `in`.dragonbra.javasteam.steam.handlers.steamunifiedmessages.UnifiedService
import `in`.dragonbra.javasteam.steam.handlers.steamunifiedmessages.callback.ServiceMethodResponse
import `in`.dragonbra.javasteam.steam.handlers.steamuser.ChatMode
import `in`.dragonbra.javasteam.steam.steamclient.callbacks.DisconnectedCallback
import `in`.dragonbra.javasteam.types.AsyncJobSingle
import `in`.dragonbra.javasteam.types.SteamID
import java.io.IOException
import java.util.EnumSet
import java.util.concurrent.CompletableFuture
import java.util.concurrent.ConcurrentHashMap
import java.util.concurrent.LinkedBlockingQueue
import java.util.concurrent.ThreadPoolExecutor
import java.util.concurrent.TimeUnit
import kotlin.math.abs

/**
 * The account's friends and groups and what is written there, over a connection of its own that is
 * open while the chat is on view or its notifications are wanted. One for the whole process, see
 * [of]; [changed] and [alerts] are told on the main thread.
 */
class Chat private constructor(private val context: Context, private val session: Session) : Talks {
    private val main = Handler(Looper.getMainLooper())
    /** Its threads end when the chat has been left alone for a while. */
    private val worker = ThreadPoolExecutor(3, 3, 30, TimeUnit.SECONDS, LinkedBlockingQueue<Runnable>()).apply {
        allowCoreThreadTimeOut(true)
    }
    /** Read anew each time: a game's process and the app's share them. */
    private val prefs get() = ChatAlerts.settings(context)
    private val me = session.steamId.toLongOrNull() ?: 0L

    @Volatile
    private var link: SteamLink? = null

    /** The screens of the app are about. */
    @Volatile
    private var ui = false

    /** Somebody else wants to hear of messages while they are not. */
    @Volatile
    private var watching = false

    private val avatars = ConcurrentHashMap<Long, String>()
    private val unread = ConcurrentHashMap<Peer, Int>()
    private val talks = ConcurrentHashMap<Peer, List<Message>>()
    /** Conversations whose history has been read, and whether there is more before it. */
    private val older = ConcurrentHashMap<Peer, Boolean>()
    /** The last thing said with a friend, and when. */
    private val last = ConcurrentHashMap<Long, Pair<String?, Long>>()
    private val playing = ConcurrentHashMap<Long, Playing>()
    private val writingUntil = ConcurrentHashMap<Long, Long>()
    private val listed = ConcurrentHashMap<Long, Friend>()
    /** For which game each friend has already been asked how to join. */
    private val asked = ConcurrentHashMap<Long, Int>()
    private val groupsLock = Any()

    /** Messages and photos go out one after another, in the order they were written. */
    private val outbox = ThreadPoolExecutor(1, 1, 30, TimeUnit.SECONDS, LinkedBlockingQueue<Runnable>()).apply {
        allowCoreThreadTimeOut(true)
    }
    /** How far each photo on its way has got. */
    private val sent = ConcurrentHashMap<Uri, Int>()

    @Volatile
    private var down = false
    override val linked get() = !down

    /** The conversation on screen is to be read anew, as the connection was lost meanwhile. */
    @Volatile
    private var stale = false
    private var attempts = 0
    private val reconnection = Runnable { reconnect() }

    /** The account's emoticons and stickers, once asked for. */
    @Volatile
    private var inventory: Pair<List<String>, List<String>>? = null
    private val inventoryLock = Any()
    /** Done when Steam has answered what was asked of the emoticons. */
    @Volatile
    private var inventoryTold = CompletableFuture<Unit>()

    @Volatile
    private var groups = emptyList<Group>()

    private data class Playing(val appId: Int = 0, val connect: String? = null, val lobby: Long = 0) {
        /** What the game is started with to get into theirs. Another's words: only the harmless pass. */
        val join: String?
            get() = connect?.takeIf { it.matches(HARMLESS) } ?: lobby.takeIf { it != 0L }?.let { "+connect_lobby $it" }
    }

    override var reading: Peer? = null

    override var changed: () -> Unit = {}

    /** Hears of each message from a friend that the screens are not there to show. */
    var alerts: ((friend: Long, name: String, message: Message) -> Unit)? = null

    /** Hears that a conversation has been read, here or elsewhere. */
    var seen: (friend: Long) -> Unit = {}

    override var status: Status
        get() = Status.entries.firstOrNull { it.name == prefs.getString("status", null) } ?: Status.ONLINE
        set(value) {
            prefs.edit().putString("status", value.name).apply()
            connected({ appear(it) }) { changed() }
        }

    private fun tell() = main.post { changed() }

    /** Signs on if need be, then runs [work] away from the main thread; [done] hears how it went. */
    private fun <T> connected(work: (SteamLink) -> T, done: (Result<T>) -> Unit = {}) = submit(worker, work, done)

    /** As [connected], after all that was queued before has been done. */
    private fun <T> queued(work: (SteamLink) -> T, done: (Result<T>) -> Unit = {}) = submit(outbox, work, done)

    private fun <T> submit(on: ThreadPoolExecutor, work: (SteamLink) -> T, done: (Result<T>) -> Unit) {
        if (on.isShutdown) return
        on.execute {
            val result = runCatching { work(open()) }
            main.post { done(result) }
        }
    }

    /** The connection broke off: it is made anew at once, and what was missed is read again. */
    private fun lost(gone: SteamLink) {
        main.post {
            if (link !== gone || !ui && !watching) return@post
            down = true
            stale = true
            changed()
            reconnect()
        }
    }

    private fun reconnect() {
        main.removeCallbacks(reconnection)
        if (!ui && !watching) return
        connected({ link ->
            if (stale) {
                reading?.let { fetch(link, it) }
                stale = false
            }
        }) { result ->
            if (result.isSuccess) {
                attempts = 0
            } else {
                attempts++
                main.postDelayed(reconnection, minOf(attempts, 6) * RETRY_STEP)
            }
            changed()
        }
    }

    @Synchronized
    private fun open(): SteamLink {
        link?.takeIf { it.steam.isConnected }?.let { return it }
        link?.close()
        link = null
        // Not the id that downloads sign on with, so that neither pushes the other out; and the game's
        // process has a chat of its own, which must not push out the app's.
        val process = if (Application.getProcessName().endsWith(":game")) GAME else APP
        val next = try {
            signOn(process)
        } catch (e: Exception) {
            down = true
            tell()
            throw e
        }
        link = next
        down = false
        appear(next)
        // Neither of these keeps the chat from working if Steam will not say.
        runCatching { readUnread(next) }
        runCatching { readGroups(next) }
        tell()
        return next
    }

    private fun signOn(process: Int) =
        SteamLink(session, SteamLink.loginId(context) xor process, chatMode = ChatMode.NEW_STEAM_CHAT, before = {
            val made = this
            subscribe(DisconnectedCallback::class.java) { if (!it.isUserInitiated) lost(made) }
            // The friends are told of at once after signing on, so all of this is ready before.
            steam.addHandler(Invites(this@Chat::invited))
            steam.addHandler(Calls(this@Chat::called))
            steam.addHandler(Emoticons(this@Chat::emoticonsTold))
            subscribe(PersonaStateCallback::class.java) { persona(it) }
            notified(FriendMessagesClient::class.java, CFriendMessages_IncomingMessage_Notification.Builder::class.java) { incoming(it) }
            notified(FriendMessagesClient::class.java, CFriendMessages_AckMessage_Notification.Builder::class.java) {
                unread.remove(Peer(it.steamidPartner))
                main.post { seen(it.steamidPartner) }
                tell()
            }
            notified(ChatRoomClient::class.java, CChatRoom_IncomingChatMessage_Notification.Builder::class.java) { incoming(it) }
            notified(FriendMessagesClient::class.java, CFriendMessages_MessageReaction_Notification.Builder::class.java) {
                val sticker = it.reactionType == EMessageReactionType.k_EMessageReactionType_Sticker
                reacted(Peer(it.steamidFriend), it.serverTimestamp.toLong(), it.ordinal, it.reaction, sticker, it.getIsAdd(), it.reactor == me)
            }
            notified(ChatRoomClient::class.java, CChatRoom_MessageReaction_Notification.Builder::class.java) {
                val sticker = it.reactionType == EChatRoomMessageReactionType.k_EChatRoomMessageReactionType_Sticker
                val peer = Peer(it.chatGroupId, it.chatId)
                reacted(peer, it.serverTimestamp.toLong(), it.ordinal, it.reaction, sticker, it.getIsAdd(), it.reactor == me)
            }
        })

    private fun appear(link: SteamLink) {
        // Steam tells who is about, and passes messages on, only to one who has said how they appear.
        handler(link).setPersonaState(
            when (status) {
                Status.ONLINE -> EPersonaState.Online
                Status.AWAY -> EPersonaState.Away
                Status.INVISIBLE -> EPersonaState.Invisible
            },
        )
    }

    private fun handler(link: SteamLink) = link.steam.getHandler(SteamFriends::class.java)!!

    private inline fun <reified T : UnifiedService> service(link: SteamLink): T =
        link.steam.getHandler(SteamUnifiedMessages::class.java)!!.createService(T::class.java)

    private fun <T : GeneratedMessage.Builder<T>> answer(job: AsyncJobSingle<ServiceMethodResponse<T>>): T {
        val reply = job.toFuture().get(20, TimeUnit.SECONDS)
        if (reply.result != EResult.OK) throw IOException("Steam result ${reply.result}")
        return reply.body
    }

    private fun now() = System.currentTimeMillis() / 1000

    private fun whole(account: Int) = FIRST_ACCOUNT + (account.toLong() and 0xFFFFFFFFL)

    private fun name(id: Long) = link?.let { handler(it).getFriendPersonaName(SteamID(id)) }.orEmpty()

    /** How the account sees friends: with what it takes to join their games. */
    private fun ask(link: SteamLink, ids: List<SteamID>) = handler(link).requestFriendInfo(
        ids,
        EClientPersonaStateFlag.code(
            EnumSet.of(
                EClientPersonaStateFlag.PlayerName,
                EClientPersonaStateFlag.Presence,
                EClientPersonaStateFlag.SourceID,
                EClientPersonaStateFlag.GameExtraInfo,
                EClientPersonaStateFlag.GameDataBlob,
                EClientPersonaStateFlag.RichPresence,
                EClientPersonaStateFlag.LastSeen,
            ),
        ),
    )

    private fun persona(told: PersonaStateCallback) {
        val id = told.friendId.convertToUInt64()
        val hash = told.avatarHash
        if (hash.any { it.toInt() != 0 }) {
            val name = hash.joinToString("") { byte -> "%02x".format(byte) }
            avatars[id] = "https://avatars.steamstatic.com/${name}_medium.jpg"
        }
        var now = playing[id] ?: Playing()
        val before = now.appId
        val flags = told.statusFlags
        if (EClientPersonaStateFlag.GameExtraInfo in flags || EClientPersonaStateFlag.GameDataBlob in flags) {
            now = if (told.gamePlayedAppId == before) now else Playing(told.gamePlayedAppId)
        }
        if (EClientPersonaStateFlag.RichPresence in flags) {
            now = now.copy(connect = told.richPresence.firstOrNull { it.key == "connect" }?.value?.ifEmpty { null }, lobby = told.gameLobbyId)
        }
        playing[id] = now
        // A game just started: what it takes to join is not told unasked.
        if (now.appId != 0 && EClientPersonaStateFlag.RichPresence !in flags && asked.put(id, now.appId) != now.appId) {
            connected({ ask(it, listOf(told.friendId)) })
        }
        tell()
    }

    private fun incoming(told: CFriendMessages_IncomingMessage_Notification.Builder) {
        val friend = told.steamidFriend
        val mine = told.localEcho
        val time = told.rtime32ServerTimestamp.toLong().takeIf { it > 0 } ?: now()
        when (EChatEntryType.from(told.chatEntryType)) {
            EChatEntryType.Typing -> if (!mine) {
                writingUntil[friend] = System.currentTimeMillis() + WRITING
                tell()
                main.postDelayed({ changed() }, WRITING + 100)
            }
            EChatEntryType.ChatMsg -> arrived(Peer(friend), Message(mine, told.message, time, told.ordinal))
            EChatEntryType.InviteGame -> arrived(Peer(friend), invitation(friend, mine, Rich.of(told.message).invite, time, told.ordinal))
            else -> Unit
        }
    }

    private fun incoming(told: CChatRoom_IncomingChatMessage_Notification.Builder) {
        // Who came and went is not part of what was said.
        if (told.hasServerMessage()) return
        val peer = Peer(told.chatGroupId, told.chatId)
        val sender = told.steamidSender
        val mine = sender == me
        val message = Message(mine, told.message, told.timestamp.toLong(), told.ordinal, if (mine) null else name(sender))
        arrived(peer, message)
        val named = !mine && told.hasMentions() && told.mentions.let {
            it.mentionAll || it.mentionHere || (me - FIRST_ACCOUNT).toInt() in it.mentionAccountidsList
        }
        if (named) main.post {
            // Only while the app waits for messages out of sight, or another screen is on view.
            if (alerts == null || reading == peer && ui) return@post
            val group = groups.firstOrNull { it.id == peer.id }
            val room = group?.rooms?.firstOrNull { it.id == peer.room }?.name.orEmpty()
            val title = listOfNotNull(group?.name, room.ifEmpty { null }).joinToString(" · ")
            ChatAlerts.mention(context, peer, title, message.from.orEmpty(), message)
        }
    }

    /** An invitation that came by itself, not as a line of the conversation. */
    private fun invited(friend: Long, connect: String) =
        arrived(Peer(friend), invitation(friend, false, Invite(0, connect), now(), 0))

    /** A friend is calling. What Steam said of the call is kept, to be answered with. */
    private fun called(said: UnknownFieldSet) {
        // Of the numbers told, the friend's is the one that is a person's.
        val friend = said.asMap().values.flatMap { it.fixed64List + it.varintList }
            .firstOrNull { it != me && it - FIRST_ACCOUNT in 0..0xFFFFFFFFL } ?: return
        main.post {
            if (ChatAlerts.callsMuted(context, friend)) return@post
            Ring.incoming(context, friend, name(friend)) { refuse(said) }
        }
    }

    /**
     * Tells Steam the call is not taken: what it said of the call, and "no". The library has no
     * message for this, so it is put together by the fields' numbers.
     */
    private fun refuse(said: UnknownFieldSet) = connected({ link ->
        val answer = ClientMsgProtobuf<Empty.Builder>(Empty::class.java, EMsg.ServiceMethodCallFromClient)
        answer.sourceJobID = link.steam.getNextJobID()
        answer.protoHeader.targetJobName = "VoiceChat.AnswerOneOnOneChat#1"
        val no = UnknownFieldSet.Field.newBuilder().addVarint(0).build()
        answer.body.setUnknownFields(UnknownFieldSet.newBuilder(said).addField(ACCEPTED, no).build())
        link.steam.send(answer)
    })

    private fun invitation(friend: Long, mine: Boolean, told: Invite?, time: Long, ordinal: Int): Message {
        val their = playing[friend]
        val appId = told?.appId?.takeIf { it != 0 } ?: their?.appId ?: 0
        val connect = told?.connect?.takeIf { it.matches(HARMLESS) } ?: their?.join
        return Message(mine, "", time, ordinal, invite = Invite(appId, connect))
    }

    private fun arrived(peer: Peer, message: Message) {
        if (!peer.group) {
            writingUntil.remove(peer.id)
            last[peer.id] = preview(message) to message.time
        }
        // Kept for a conversation that has not been read yet too: its history may be on the way, and
        // is joined with this when it comes.
        talks.compute(peer) { _, so ->
            val held = so.orEmpty()
            // Steam may tell of one invitation both ways.
            val told = held.takeLast(3).any { sameInvitation(it, message) } ||
                held.any { it.delivery == Delivery.SENT && key(it) == key(message) }
            if (told) held else held + message
        }
        if (peer.group) {
            synchronized(groupsLock) {
                groups = groups.map {
                    if (it.id != peer.id) it else it.copy(last = preview(message), lastTime = message.time)
                }
            }
        }
        main.post {
            if (!message.mine) {
                if (reading == peer && ui) {
                    read(peer)
                } else {
                    unread[peer] = (unread[peer] ?: 0) + 1
                    if (!peer.group && !muted(peer.id)) alerts?.invoke(peer.id, name(peer.id), message)
                }
            }
            changed()
        }
    }

    private fun key(message: Message) = Triple(message.time, message.ordinal, message.mine)

    private fun sameInvitation(one: Message, other: Message) =
        one.invite != null && one.invite.appId == other.invite?.appId && one.mine == other.mine && abs(one.time - other.time) < 5

    /**
     * What Steam has just told of a conversation, joined with what was [held]: nothing twice, what is
     * still on its way out at the end.
     */
    private fun merge(read: List<Message>, held: List<Message>, more: Boolean): List<Message> {
        val told = read.mapTo(HashSet()) { key(it) }
        // With nothing in common and more before what was read, older pages lie beyond a gap.
        val joined = !more || held.any { it.delivery == Delivery.SENT && key(it) in told }
        val rest = held.filter { message ->
            when {
                message.delivery != Delivery.SENT -> true
                key(message) in told || read.any { sameInvitation(it, message) } -> false
                // A photo kept on screen gives way to Steam's own message of it.
                message.photo != null && read.any { it.mine && message.text in it.text } -> false
                else -> joined || read.isEmpty() || ORDER.compare(message, read.last()) > 0
            }
        }
        val (done, waiting) = (read + rest).partition { it.delivery == Delivery.SENT }
        return done.sortedWith(ORDER) + waiting
    }

    private fun reacted(peer: Peer, time: Long, ordinal: Int, name: String, sticker: Boolean, on: Boolean, mine: Boolean) {
        talks.computeIfPresent(peer) { _, so ->
            so.map { message ->
                if (message.time != time || message.ordinal != ordinal) return@map message
                val old = message.reactions.firstOrNull { it.name == name && it.sticker == sticker }
                // The player's own is told of twice: by the answer to the asking and by the notice.
                if (mine && (old?.mine == true) == on) return@map message
                val count = (old?.count ?: 0) + if (on) 1 else -1
                val new = Reaction(name, sticker, count, if (mine) on else old?.mine == true)
                val all = if (old == null) message.reactions + new else message.reactions.map { if (it === old) new else it }
                message.copy(reactions = all.filter { it.count > 0 })
            }
        }
        tell()
    }

    private fun preview(message: Message): String? =
        if (message.invite != null) null else preview(Rich.of(message.text))

    /** A message in the list of friends: what has no words is named. */
    private fun preview(shown: Rich) = shown.text.ifEmpty {
        shown.name?.let { ":$it:" } ?: shown.picture?.let { Language.wrap(context).getString(R.string.chat_photo) }.orEmpty()
    }

    private fun readUnread(link: SteamLink) {
        val request = CFriendsMessages_GetActiveMessageSessions_Request.newBuilder()
            .setLastmessageSince(0)
            .setOnlySessionsWithMessages(true)
            .build()
        val reply = answer(service<FriendMessages>(link).getActiveMessageSessions(request))
        for (talk in reply.messageSessionsList) {
            val friend = whole(talk.accountidFriend)
            val time = talk.lastMessage.toLong() and 0xFFFFFFFFL
            if ((last[friend]?.second ?: 0) < time) last[friend] = null to time
            val peer = Peer(friend)
            if (talk.unreadMessageCount > 0 && reading != peer) unread[peer] = talk.unreadMessageCount else unread.remove(peer)
        }
    }

    private fun readGroups(link: SteamLink) {
        val rooms = service<ChatRoom>(link)
        val reply = answer(rooms.getMyChatRoomGroups(CChatRoom_GetMyChatRoomGroups_Request.newBuilder().build()))
        groups = reply.chatRoomGroupsList.map { pair ->
            val summary = pair.groupSummary
            val read = pair.userChatGroupState.userChatRoomStateList.associate { it.chatId to it.timeLastAck }
            for (room in summary.chatRoomsList) {
                val peer = Peer(summary.chatGroupId, room.chatId)
                // How many are new Steam does not say, only that there are some.
                val new = room.timeLastMessage > (read[room.chatId] ?: 0) && whole(room.accountidLastMessage) != me
                if (new && reading != peer) unread.putIfAbsent(peer, 1) else unread.remove(peer)
            }
            val latest = summary.chatRoomsList.maxByOrNull { it.timeLastMessage }
            Group(
                summary.chatGroupId,
                summary.chatGroupName,
                summary.avatarUgcUrl.takeIf { it.startsWith("https://") },
                summary.chatRoomsList.sortedBy { it.sortOrder }.map { Room(it.chatId, it.chatName) },
                last = latest?.lastMessage?.let { preview(Rich.of(it)) }?.ifEmpty { null },
                lastTime = latest?.timeLastMessage?.toLong() ?: 0,
            )
        }
        if (groups.isEmpty()) return
        // Only of the groups named here is each new message told.
        val active = CChatRoom_SetSessionActiveChatRoomGroups_Request.newBuilder()
        for (group in groups) active.addChatGroupIds(group.id)
        answer(rooms.setSessionActiveChatRoomGroups(active.build()))
    }

    override fun start() {
        ui = true
        connected({}) { changed() }
    }

    /** Signs off, so that nothing is held while the chat is not in use. */
    override fun close() {
        ui = false
        reading = null
        if (!watching) disconnect()
    }

    /** Holds the connection for notifications, or lets it go. */
    fun watch(on: Boolean) {
        watching = on
        if (on) keep() else if (!ui) disconnect()
    }

    /** Connects again if the connection was lost. */
    fun keep() = reconnect()

    private fun disconnect() {
        if (worker.isShutdown) return
        worker.execute {
            synchronized(this) {
                // Looked at again since.
                if (ui || watching) return@synchronized
                link?.close()
                link = null
                down = false
            }
        }
    }

    override fun friends(done: (Result<Roster>) -> Unit) = connected({ link ->
        val handler = handler(link)
        var waited = 0
        // The list arrives a moment after the sign-on, and the names a moment after that.
        while (handler.getFriendCount() == 0 && waited++ < 20) Thread.sleep(250)
        val all = (0 until handler.getFriendCount()).map { handler.getFriendByIndex(it) }
        val ids = all.filter { handler.getFriendRelationship(it) == EFriendRelationship.Friend }
        val requests = all.count { handler.getFriendRelationship(it) == EFriendRelationship.RequestRecipient }
        val nameless = ids.filter { handler.getFriendPersonaName(it).isNullOrEmpty() }
        if (nameless.isNotEmpty()) {
            ask(link, nameless)
            Thread.sleep(1500)
        }
        val unasked = ids.filter {
            val game = handler.getFriendGameAppId(it)
            game != 0 && asked.put(it.convertToUInt64(), game) != game
        }
        if (unasked.isNotEmpty()) ask(link, unasked)
        val list = ids.map { known(link, it) }.filter { it.name.isNotEmpty() }.sortedWith(
            compareByDescending<Friend> { it.unread > 0 }
                .thenByDescending { it.lastTime }
                .thenBy(String.CASE_INSENSITIVE_ORDER) { it.name },
        )
        listed.clear()
        list.forEach { listed[it.id] = it }
        Roster(
            list,
            groups.map { group ->
                group.copy(unread = group.rooms.sumOf { unread[Peer(group.id, it.id)] ?: 0 })
            }.sortedByDescending { it.lastTime },
            requests,
        )
    }) { result ->
        done(result)
        result.onSuccess { previews(it.friends) }
    }

    private fun known(link: SteamLink, id: SteamID): Friend {
        val handler = handler(link)
        val key = id.convertToUInt64()
        val state = handler.getFriendPersonaState(id)
        val game = handler.getFriendGamePlayedName(id)?.ifEmpty { null }
        val said = last[key]
        return Friend(
            key,
            handler.getFriendPersonaName(id).orEmpty(),
            avatars[key],
            online = state != EPersonaState.Offline,
            away = state == EPersonaState.Away || state == EPersonaState.Snooze || state == EPersonaState.Busy,
            game = game,
            unread = unread[Peer(key)] ?: 0,
            appId = handler.getFriendGameAppId(id),
            join = if (game == null) null else playing[key]?.join,
            last = said?.first,
            lastTime = said?.second ?: 0,
        )
    }

    override fun friend(id: Long): Friend? = link?.let { known(it, SteamID(id)) }?.takeIf { it.name.isNotEmpty() } ?: listed[id]

    private var previewing = false

    /** Fetches the words of the latest conversations, of which Steam only gave the times. */
    private fun previews(list: List<Friend>) {
        val wanted = list.filter { it.lastTime > 0 && it.last == null }.sortedByDescending { it.lastTime }.take(PREVIEWS)
        if (wanted.isEmpty() || previewing) return
        previewing = true
        connected({ link ->
            for (friend in wanted) {
                // Where Steam has no words for it, it is not asked about again.
                val latest = runCatching { recent(link, friend.id, 1, null).first.lastOrNull() }.getOrNull()
                last[friend.id] = latest?.let(::preview).orEmpty() to (latest?.time ?: friend.lastTime)
            }
        }) {
            previewing = false
            changed()
        }
    }

    /** Messages with a friend up to [before], oldest first, and whether there are more. */
    private fun recent(link: SteamLink, friend: Long, count: Int, before: Message?): Pair<List<Message>, Boolean> {
        val request = CFriendMessages_GetRecentMessages_Request.newBuilder()
            .setSteamid1(me)
            .setSteamid2(friend)
            .setCount(count)
            // Stickers and pictures marked as what they are.
            .setBbcodeFormat(true)
        if (before != null) request.setTimeLast(before.time.toInt()).setOrdinalLast(before.ordinal)
        val reply = answer(service<FriendMessages>(link).getRecentMessages(request.build()))
        val mine = SteamID(me).accountID
        val read = reply.messagesList.map {
            val own = it.accountid.toLong() and 0xFFFFFFFFL == mine
            val time = it.timestamp.toLong()
            val invite = Rich.of(it.message).invite
            val message = if (invite != null) invitation(friend, own, invite, time, it.ordinal) else Message(own, it.message, time, it.ordinal)
            message.copy(
                reactions = it.reactionsList.map { reaction ->
                    Reaction(
                        reaction.reaction,
                        reaction.reactionType == EMessageReactionType.k_EMessageReactionType_Sticker,
                        reaction.reactorsCount,
                        reaction.reactorsList.any { who -> (who.toLong() and 0xFFFFFFFFL) == mine },
                    )
                },
            )
        }.sortedWith(ORDER)
        return read to reply.moreAvailable
    }

    private fun recent(link: SteamLink, peer: Peer, before: Message?): Pair<List<Message>, Boolean> {
        if (!peer.group) return recent(link, peer.id, PAGE, before)
        fun page(time: Int?, ordinal: Int) = CChatRoom_GetMessageHistory_Request.newBuilder()
            .setChatGroupId(peer.id)
            .setChatId(peer.room)
            .setMaxCount(PAGE)
            .also { if (time != null) it.setLastTime(time).setLastOrdinal(ordinal) }
            .let { answer(service<ChatRoom>(link).getMessageHistory(it.build())) }
        var reply = page(before?.time?.toInt(), before?.ordinal ?: 0)
        var said = reply.messagesList.filter { !it.hasServerMessage() && !it.deleted }
        // A page of nothing but who came and went is not the end of what was written: it is passed over.
        var passed = 0
        while (said.isEmpty() && reply.moreAvailable && reply.messagesCount > 0 && passed++ < PASSED) {
            Thread.sleep(500)
            val oldest = reply.messagesList.minByOrNull { it.serverTimestamp.toLong() shl 32 or (it.ordinal.toLong() and 0xFFFFFFFFL) }!!
            reply = page(oldest.serverTimestamp, oldest.ordinal)
            said = reply.messagesList.filter { !it.hasServerMessage() && !it.deleted }
        }
        val nameless = said.map { SteamID(whole(it.sender)) }.distinct()
            .filter { handler(link).getFriendPersonaName(it).isNullOrEmpty() }
        if (nameless.isNotEmpty()) {
            ask(link, nameless)
            Thread.sleep(1500)
        }
        val read = said.map {
            val sender = whole(it.sender)
            val own = sender == me
            val reactions = it.reactionsList.map { reaction ->
                Reaction(
                    reaction.reaction,
                    reaction.reactionType == EChatRoomMessageReactionType.k_EChatRoomMessageReactionType_Sticker,
                    reaction.numReactors,
                    reaction.getHasUserReacted(),
                )
            }
            Message(own, it.message, it.serverTimestamp.toLong(), it.ordinal, if (own) null else name(sender), reactions = reactions)
        }.sortedWith(ORDER)
        return read to reply.moreAvailable
    }

    // Read anew at every asking: what was said while nobody listened is only at Steam.
    override fun history(peer: Peer, done: (Result<Unit>) -> Unit) = connected({ link -> fetch(link, peer) }, done)

    private fun fetch(link: SteamLink, peer: Peer) {
        val (read, more) = recent(link, peer, null)
        var earlier = false
        talks.compute(peer) { _, so ->
            val joined = merge(read, so.orEmpty(), more)
            earlier = read.isNotEmpty() && ORDER.compare(joined.first(), read.first()) < 0
            joined
        }
        // Where older pages are still held, what Steam said of the oldest of them stands.
        if (!earlier || !older.containsKey(peer)) older[peer] = more
    }

    override fun older(peer: Peer, done: (Result<Unit>) -> Unit) = connected({ link ->
        val first = talks[peer]?.firstOrNull { it.delivery == Delivery.SENT }
        // Nothing to count back from: there is no asking for what came before.
        if (first == null) older[peer] = false
        else if (older[peer] == true) {
            val (read, more) = recent(link, peer, first)
            val new = read.filter { ORDER.compare(it, first) < 0 }
            talks.computeIfPresent(peer) { _, so -> new + so }
            older[peer] = more && new.isNotEmpty()
        }
    }, done)

    override fun hasOlder(peer: Peer) = older[peer] == true

    override fun talk(peer: Peer): List<Message> = talks[peer].orEmpty()

    override fun read(peer: Peer) {
        val new = unread.remove(peer)
        if (!peer.group) seen(peer.id)
        // Only what was new is worth telling Steam of.
        if (new == null && reading != peer) return
        connected({ link ->
            val time = now().toInt()
            if (peer.group) {
                service<ChatRoom>(link).ackChatMessage(
                    CChatRoom_AckChatMessage_Notification.newBuilder()
                        .setChatGroupId(peer.id).setChatId(peer.room).setTimestamp(time).build(),
                )
            } else {
                service<FriendMessages>(link).ackMessage(
                    CFriendMessages_AckMessage_Notification.newBuilder()
                        .setSteamidPartner(peer.id).setTimestamp(time).build(),
                )
            }
        })
    }

    override fun unread() = unread.entries.sumOf { it.value }

    override fun unread(peer: Peer) = unread[peer] ?: 0

    override fun send(peer: Peer, text: String) {
        val waiting = Message(true, text, now(), delivery = Delivery.SENDING)
        talks.compute(peer) { _, so -> so.orEmpty() + waiting }
        tell()
        deliver(peer, waiting)
    }

    private fun deliver(peer: Peer, waiting: Message) = queued({ link ->
        val bbcode = waiting.text.startsWith("[sticker ")
        // Steam says how it wrote the message down, emoticons marked as such.
        val (time, ordinal, written) = if (peer.group) {
            val request = CChatRoom_SendChatMessage_Request.newBuilder()
                .setChatGroupId(peer.id).setChatId(peer.room).setMessage(waiting.text).build()
            answer(service<ChatRoom>(link).sendChatMessage(request)).let { Triple(it.serverTimestamp, it.ordinal, it.modifiedMessage) }
        } else {
            val request = CFriendMessages_SendMessage_Request.newBuilder()
                .setSteamid(peer.id)
                .setChatEntryType(EChatEntryType.ChatMsg.code())
                .setMessage(waiting.text)
                .setContainsBbcode(bbcode)
                .build()
            answer(service<FriendMessages>(link).sendMessage(request)).let { Triple(it.serverTimestamp, it.ordinal, it.modifiedMessage) }
        }
        val text = written.ifEmpty { waiting.text }
        waiting.copy(text = text, time = time.toLong(), ordinal = ordinal, delivery = Delivery.SENT)
    }) { result ->
        val now = result.getOrNull() ?: waiting.copy(delivery = Delivery.FAILED)
        if (result.isSuccess && !peer.group) last[peer.id] = preview(now) to now.time
        replace(peer, waiting, now)
    }

    /** [with] null takes [message] away. */
    private fun replace(peer: Peer, message: Message, with: Message?) {
        talks.computeIfPresent(peer) { _, so ->
            // Steam may have told of the message already, by itself or in a history read meanwhile.
            val rest = if (with?.delivery != Delivery.SENT) so
            else so.filter { it === message || it.delivery != Delivery.SENT || key(it) != key(with) }
            rest.mapNotNull { if (it === message) with else it }
        }
        changed()
    }

    override fun photo(peer: Peer, picture: Uri) {
        val waiting = Message(true, "", now(), delivery = Delivery.SENDING, photo = picture)
        talks.compute(peer) { _, so -> so.orEmpty() + waiting }
        tell()
        upload(peer, waiting)
    }

    private fun upload(peer: Peer, waiting: Message) {
        if (outbox.isShutdown) return
        outbox.execute {
            val result = runCatching { sendPhoto(peer, waiting) }
            main.post {
                if (result.isSuccess) changed() else replace(peer, waiting, waiting.copy(delivery = Delivery.FAILED))
            }
        }
    }

    /** Tries again and again for about a minute: a connection or a sign-in that went bad is made anew. */
    private fun sendPhoto(peer: Peer, waiting: Message) {
        val picture = waiting.photo!!
        val photo = ChatUpload.read(context, picture)
        val started = now()
        val committed = mutableListOf<String>()
        var tried = 0
        try {
            while (true) {
                try {
                    // A send whose answer was lost may have arrived: it must not go twice.
                    if (committed.isNotEmpty() && written(peer, committed, photo.sha, started)) break
                    var told = 0
                    ChatUpload.send(WebSession.get(context, session), photo, peer, { committed += it }) {
                        sent[picture] = it
                        // Not at every piece: the whole conversation is drawn again for it.
                        if (it - told >= 10) {
                            told = it
                            tell()
                        }
                    }
                    break
                } catch (e: Exception) {
                    val wait = TRIES.getOrNull(tried++) ?: throw e
                    if (e is ChatUpload.Refused) WebSession.clear(context)
                    Thread.sleep(wait)
                }
            }
        } finally {
            sent.remove(picture)
        }
        // Steam writes the message itself, and not always at once: until it is read, ours stays.
        val there = LOOKS.any { wait ->
            Thread.sleep(wait)
            runCatching { written(peer, committed, photo.sha, started) }.getOrDefault(false)
        }
        val kept = waiting.copy(delivery = Delivery.SENT, time = now(), text = "/ugc/${committed.last()}/")
        talks.computeIfPresent(peer) { _, so ->
            so.mapNotNull { if (it !== waiting) it else kept.takeUnless { there } }
        }
    }

    /** Reads the conversation anew and says whether the picture stands in it. */
    private fun written(peer: Peer, committed: List<String>, sha: String, since: Long): Boolean {
        fetch(open(), peer)
        return talks[peer].orEmpty().any { message ->
            message.mine && message.photo == null && message.delivery == Delivery.SENT &&
                (committed.any { "/ugc/$it/" in message.text } ||
                    message.text.contains(sha, ignoreCase = true) && message.time >= since - 120)
        }
    }

    override fun retry(peer: Peer, message: Message) {
        if (message.delivery != Delivery.FAILED) return
        val again = message.copy(delivery = Delivery.SENDING)
        replace(peer, message, again)
        if (again.photo != null) upload(peer, again) else deliver(peer, again)
    }

    override fun progress(message: Message) = message.photo?.let { sent[it] }

    override fun discard(peer: Peer, message: Message) {
        if (message.delivery == Delivery.FAILED) replace(peer, message, null)
    }

    override fun react(peer: Peer, message: Message, name: String, sticker: Boolean, on: Boolean, done: (Result<Unit>) -> Unit) =
        connected({ link ->
            if (peer.group) {
                val type = if (sticker) EChatRoomMessageReactionType.k_EChatRoomMessageReactionType_Sticker
                else EChatRoomMessageReactionType.k_EChatRoomMessageReactionType_Emoticon
                val request = CChatRoom_UpdateMessageReaction_Request.newBuilder()
                    .setChatGroupId(peer.id).setChatId(peer.room)
                    .setServerTimestamp(message.time.toInt()).setOrdinal(message.ordinal)
                    .setReactionType(type).setReaction(name).setIsAdd(on).build()
                answer(service<ChatRoom>(link).updateMessageReaction(request))
            } else {
                val type = if (sticker) EMessageReactionType.k_EMessageReactionType_Sticker
                else EMessageReactionType.k_EMessageReactionType_Emoticon
                val request = CFriendMessages_UpdateMessageReaction_Request.newBuilder()
                    .setSteamid(peer.id)
                    .setServerTimestamp(message.time.toInt()).setOrdinal(message.ordinal)
                    .setReactionType(type).setReaction(name).setIsAdd(on).build()
                answer(service<FriendMessages>(link).updateMessageReaction(request))
            }
            reacted(peer, message.time, message.ordinal, name, sticker, on, mine = true)
        }, done)

    private var typed = 0L

    override fun typing(peer: Peer) {
        val time = System.currentTimeMillis()
        if (peer.group || status == Status.INVISIBLE || time - typed < TYPED_EVERY) return
        typed = time
        connected({ handler(it).sendChatMessage(SteamID(peer.id), EChatEntryType.Typing, "") })
    }

    override fun writing(peer: Peer) = !peer.group && (writingUntil[peer.id] ?: 0) > System.currentTimeMillis()

    override fun invite(friend: Long, done: (Result<Boolean>) -> Unit) = connected({ link ->
        // What the account plays right now, here or on a computer.
        ask(link, listOf(SteamID(me)))
        Thread.sleep(1500)
        val own = playing[me] ?: return@connected false
        val connect = own.join ?: return@connected false
        val invite = ClientMsgProtobuf<CMsgClientInviteToGame.Builder>(CMsgClientInviteToGame::class.java, EMsg.ClientInviteToGame)
        invite.body.setSteamIdDest(friend).setConnectString(connect)
        link.steam.send(invite)
        val message = Message(true, "", now(), invite = Invite(own.appId, connect))
        talks.computeIfPresent(Peer(friend)) { _, so -> so + message }
        tell()
        true
    }, done)

    override fun remove(friend: Long, done: (Result<Unit>) -> Unit) = connected({ link ->
        handler(link).removeFriend(SteamID(friend))
        // Steam's word of it takes a moment.
        Thread.sleep(1000)
        listed.remove(friend)
        unread.remove(Peer(friend))
        Unit
    }, done)

    /**
     * Asked over the chat's own connection, as Steam's client asks: the web API has no such method,
     * and the one of the services knows nothing of stickers.
     */
    private fun owned(link: SteamLink): Pair<List<String>, List<String>> {
        synchronized(inventoryLock) {
            inventory?.let { return it }
            val told = CompletableFuture<Unit>().also { inventoryTold = it }
            link.steam.send(
                ClientMsgProtobuf<CMsgClientGetEmoticonList.Builder>(CMsgClientGetEmoticonList::class.java, EMsg.ClientGetEmoticonList),
            )
            told.get(20, TimeUnit.SECONDS)
            return inventory!!
        }
    }

    private fun emoticonsTold(told: CMsgClientEmoticonList.Builder) {
        val faces = told.emoticonsList.sortedByDescending { it.timeLastUsed }.map { it.name.trim(':') }
        inventory = faces to told.stickersList.sortedByDescending { it.timeLastUsed }.map { it.name }
        inventoryTold.complete(Unit)
    }

    override fun emoticons(done: (Result<List<String>>) -> Unit) = connected({ owned(it).first }, done)

    private fun mutedSet() = prefs.getStringSet("muted", emptySet()).orEmpty()

    override fun muted(friend: Long) = friend.toString() in mutedSet()

    override fun mute(friend: Long, on: Boolean) {
        val next = if (on) mutedSet() + friend.toString() else mutedSet() - friend.toString()
        prefs.edit().putStringSet("muted", next).apply()
    }

    /** Invitations into games arrive as a kind of message that the library passes by. */
    private class Invites(private val heard: (Long, String) -> Unit) : ClientMsgHandler() {
        override fun handleMsg(packetMsg: IPacketMsg) {
            if (packetMsg.msgType != EMsg.ClientInviteToGame) return
            val told = ClientMsgProtobuf<CMsgClientInviteToGame.Builder>(CMsgClientInviteToGame::class.java, packetMsg).body
            heard(told.steamIdSrc, told.connectString)
        }
    }

    /** The account's emoticons and stickers: a message that the library passes by too. */
    private class Emoticons(private val heard: (CMsgClientEmoticonList.Builder) -> Unit) : ClientMsgHandler() {
        override fun handleMsg(packetMsg: IPacketMsg) {
            if (packetMsg.msgType != EMsg.ClientEmoticonList) return
            heard(ClientMsgProtobuf<CMsgClientEmoticonList.Builder>(CMsgClientEmoticonList::class.java, packetMsg).body)
        }
    }

    /** Calls arrive as a notice of a service that the library does not have. */
    private class Calls(private val heard: (UnknownFieldSet) -> Unit) : ClientMsgHandler() {
        override fun handleMsg(packetMsg: IPacketMsg) {
            if (packetMsg.msgType != EMsg.ServiceMethod) return
            val told = ClientMsgProtobuf<Empty.Builder>(Empty::class.java, packetMsg)
            if (told.protoHeader.targetJobName == "VoiceChatClient.NotifyOneOnOneChatRequested#1") heard(told.body.unknownFields)
        }
    }

    companion object {
        /** Where the answer to a call says whether it is taken. */
        private const val ACCEPTED = 3
        private const val APP = 0x43484154
        private const val GAME = 0x43484147
        private const val FIRST_ACCOUNT = 76561197960265728L
        private const val PAGE = 50
        /** How many pages with nothing written on them are gone past at one asking. */
        private const val PASSED = 20
        private const val PREVIEWS = 30
        private const val WRITING = 12_000L
        private const val TYPED_EVERY = 5_000L
        private const val RETRY_STEP = 5_000L
        /** The waits before a photo is sent again, and before it is looked for in the conversation. */
        private val TRIES = longArrayOf(1_000, 3_000, 6_000, 12_000, 20_000, 30_000)
        private val LOOKS = longArrayOf(0, 1_000, 2_000, 4_000)
        private val HARMLESS = Regex("[A-Za-z0-9 _+=:.,/@#?-]{1,255}")
        private val ORDER = compareBy<Message>({ it.time }, { it.ordinal })

        /** Under this begin the names unfinished messages are kept by, in [ChatAlerts.settings]. */
        const val DRAFT = "draft_"

        private var shared: Chat? = null

        /** The chat of this process for [session], the same for its screens and its notifications. */
        @Synchronized
        fun of(context: Context, session: Session): Chat {
            shared?.takeIf { it.session.steamId == session.steamId && !it.worker.isShutdown }?.let { return it }
            forget()
            return Chat(context.applicationContext, session).also { shared = it }
        }

        /** The account is signed out. */
        @Synchronized
        fun forget() {
            val gone = shared ?: return
            shared = null
            gone.watching = false
            gone.ui = false
            gone.alerts = null
            gone.disconnect()
            gone.worker.shutdown()
            gone.outbox.shutdown()
            // What was begun to be written is the account's, and goes with it.
            val prefs = ChatAlerts.settings(gone.context)
            val drafts = prefs.all.keys.filter { it.startsWith(DRAFT) }
            prefs.edit().apply { drafts.forEach { remove(it) } }.apply()
        }
    }
}
