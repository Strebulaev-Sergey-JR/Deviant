package app.gamedeck.play

import app.gamedeck.SteamLink
import app.gamedeck.light.LobbyFilter
import app.gamedeck.light.LobbyInfo
import app.gamedeck.light.LobbyMember
import app.gamedeck.light.LobbyNews
import app.gamedeck.light.Matchmaking
import app.gamedeck.light.Outcome
import com.google.protobuf.ByteString
import `in`.dragonbra.javasteam.base.ClientMsgProtobuf
import `in`.dragonbra.javasteam.base.IPacketMsg
import `in`.dragonbra.javasteam.enums.ELobbyComparison
import `in`.dragonbra.javasteam.enums.ELobbyDistanceFilter
import `in`.dragonbra.javasteam.enums.ELobbyType
import `in`.dragonbra.javasteam.enums.EMsg
import `in`.dragonbra.javasteam.enums.EResult
import `in`.dragonbra.javasteam.protobufs.steamclient.SteammessagesClientserverMms.CMsgClientMMSLobbyChatMsg
import `in`.dragonbra.javasteam.protobufs.steamclient.SteammessagesClientserverMms.CMsgClientMMSSendLobbyChatMsg
import `in`.dragonbra.javasteam.steam.handlers.ClientMsgHandler
import `in`.dragonbra.javasteam.steam.handlers.steammatchmaking.DistanceFilter
import `in`.dragonbra.javasteam.steam.handlers.steammatchmaking.Lobby
import `in`.dragonbra.javasteam.steam.handlers.steammatchmaking.NearValueFilter
import `in`.dragonbra.javasteam.steam.handlers.steammatchmaking.NumericalFilter
import `in`.dragonbra.javasteam.steam.handlers.steammatchmaking.SlotsAvailableFilter
import `in`.dragonbra.javasteam.steam.handlers.steammatchmaking.SteamMatchmaking
import `in`.dragonbra.javasteam.steam.handlers.steammatchmaking.StringFilter
import `in`.dragonbra.javasteam.steam.handlers.steammatchmaking.callback.LobbyDataCallback
import `in`.dragonbra.javasteam.steam.handlers.steammatchmaking.callback.UserJoinedLobbyCallback
import `in`.dragonbra.javasteam.steam.handlers.steammatchmaking.callback.UserLeftLobbyCallback
import `in`.dragonbra.javasteam.types.SteamID
import java.io.IOException
import java.util.concurrent.CompletableFuture

/**
 * Lobbies on Steam's servers, over the connection that is there. [wait] runs what waits for an
 * answer. The library has all of it but what is said in a lobby.
 */
class SteamLobbies(private val app: Int, private val link: () -> SteamLink?, private val wait: (() -> Unit) -> Unit) : Matchmaking {
    @Volatile private var news: LobbyNews? = null

    override fun listen(news: LobbyNews) {
        this.news = news
    }

    /** Hears of what Steam says unasked, on a connection that is being made. */
    fun hear(link: SteamLink) {
        link.steam.addHandler(Words())
        link.subscribe(LobbyDataCallback::class.java) { if (it.appID == app) news?.lobby(info(it.lobby)) }
        link.subscribe(UserJoinedLobbyCallback::class.java) {
            if (it.appID == app) news?.joined(it.lobbySteamID.convertToUInt64(), it.user.steamID.convertToUInt64(), it.user.personaName)
        }
        link.subscribe(UserLeftLobbyCallback::class.java) {
            if (it.appID == app) news?.left(it.lobbySteamID.convertToUInt64(), it.user.steamID.convertToUInt64())
        }
    }

    fun lost() = news?.lost()

    private inner class Words : ClientMsgHandler() {
        override fun handleMsg(packetMsg: IPacketMsg) {
            if (packetMsg.msgType != EMsg.ClientMMSLobbyChatMsg) return
            val said = ClientMsgProtobuf<CMsgClientMMSLobbyChatMsg.Builder>(CMsgClientMMSLobbyChatMsg::class.java, packetMsg).body
            if (said.appId == app) news?.said(said.steamIdLobby, said.steamIdSender, said.lobbyMessage.toByteArray())
        }
    }

    private fun matchmaking() = link()?.steam?.getHandler(SteamMatchmaking::class.java)

    private fun info(lobby: Lobby) = LobbyInfo(
        lobby.steamID.convertToUInt64(), lobby.lobbyType.code(), lobby.lobbyFlags, lobby.ownerSteamID?.convertToUInt64() ?: 0,
        lobby.maxMembers, lobby.numMembers, lobby.metadata,
        lobby.members.takeIf { it.isNotEmpty() }?.map { LobbyMember(it.steamID.convertToUInt64(), it.personaName, it.metadata) },
    )

    /** Sends at once and waits elsewhere; null is heard where nothing was sent or nothing came back. */
    private fun <T : Any> ask(send: (SteamMatchmaking) -> CompletableFuture<T>?, done: (T?) -> Unit): Boolean {
        val sent = try {
            matchmaking()?.let(send)
        } catch (e: Exception) {
            null
        }
        wait {
            done(
                try {
                    sent?.answer()
                } catch (e: IOException) {
                    null
                },
            )
        }
        return sent != null
    }

    override fun list(filters: List<LobbyFilter>, most: Int, done: (List<LobbyInfo>?) -> Unit) {
        val asked = filters.mapNotNull {
            val comparison = ELobbyComparison.from(it.comparison)
            when (it.kind) {
                0 -> comparison?.let { how -> StringFilter(it.key, it.words, how) }
                1 -> comparison?.let { how -> NumericalFilter(it.key, it.value, how) }
                2 -> SlotsAvailableFilter(it.value)
                3 -> NearValueFilter(it.key, it.value)
                4 -> ELobbyDistanceFilter.from(it.value)?.let(::DistanceFilter)
                else -> null
            }
        }
        ask({ it.getLobbyList(app, asked, most)?.toFuture() }) { said ->
            done(said?.takeIf { it.result == EResult.OK }?.lobbies?.map(::info))
        }
    }

    override fun create(type: Int, limit: Int, done: (Int, LobbyInfo?) -> Unit) {
        val kind = ELobbyType.from(type) ?: return done(Outcome.INVALID, null)
        var handler: SteamMatchmaking? = null
        ask({
            handler = it
            it.createLobby(app, kind, limit)?.toFuture()
        }) { said ->
            val made = said?.takeIf { it.result == EResult.OK }?.let { handler?.getLobby(app, it.lobbySteamID) }
            val outcome = said?.result?.code() ?: Outcome.NO_CONNECTION
            done(if (made == null && outcome == Outcome.OK) Outcome.FAIL else outcome, made?.let(::info))
        }
    }

    override fun join(lobby: Long, done: (Int, LobbyInfo?) -> Unit) {
        ask({ it.joinLobby(app, SteamID(lobby))?.toFuture() }) { said ->
            done(said?.chatRoomEnterResponse?.code() ?: FAILED, said?.lobby?.let(::info))
        }
    }

    override fun leave(lobby: Long) {
        ask({ it.leaveLobby(app, SteamID(lobby)).toFuture() }) {}
    }

    override fun fetch(lobby: Long, done: (LobbyInfo?) -> Unit) {
        ask({ it.getLobbyData(app, SteamID(lobby)).toFuture() }) { said -> done(said?.lobby?.let(::info)) }
    }

    override fun change(lobby: Long, type: Int, flags: Int, limit: Int, data: Map<String, String>, done: (Boolean) -> Unit): Boolean {
        val kind = ELobbyType.from(type) ?: return false
        return ask({ it.setLobbyData(app, SteamID(lobby), kind, limit, flags, data).toFuture() }) { done(it?.result == EResult.OK) }
    }

    override fun changeMember(lobby: Long, data: Map<String, String>, done: (Boolean) -> Unit) =
        ask({ it.setLobbyMemberData(app, SteamID(lobby), data)?.toFuture() }) { done(it?.result == EResult.OK) }

    override fun own(lobby: Long, user: Long, done: (Boolean) -> Unit) =
        ask({ it.setLobbyOwner(app, SteamID(lobby), SteamID(user)).toFuture() }) { done(it?.result == EResult.OK) }

    /** Steam does not say whether an invitation arrived. */
    override fun invite(lobby: Long, user: Long): Boolean {
        matchmaking()?.inviteToLobby(app, SteamID(lobby), SteamID(user)) ?: return false
        return true
    }

    override fun say(lobby: Long, words: ByteArray): Boolean {
        val client = link()?.steam ?: return false
        val message = ClientMsgProtobuf<CMsgClientMMSSendLobbyChatMsg.Builder>(CMsgClientMMSSendLobbyChatMsg::class.java, EMsg.ClientMMSSendLobbyChatMsg)
        message.protoHeader.routingAppid = app
        message.body.appId = app
        message.body.steamIdLobby = lobby
        message.body.lobbyMessage = ByteString.copyFrom(words)
        client.send(message)
        return true
    }

    private companion object {
        /** Steam's number for joining having failed. */
        const val FAILED = 5
    }
}
