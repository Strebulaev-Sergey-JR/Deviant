package app.gamedeck.play

import app.gamedeck.light.Entry
import app.gamedeck.light.Packed
import app.gamedeck.light.StatsBook
import app.gamedeck.light.StatsPost
import app.gamedeck.light.Unpacked
import app.gamedeck.light.Uploaded
import com.google.protobuf.ByteString
import com.google.protobuf.GeneratedMessage
import `in`.dragonbra.javasteam.base.ClientMsgProtobuf
import `in`.dragonbra.javasteam.base.IPacketMsg
import `in`.dragonbra.javasteam.enums.EMsg
import `in`.dragonbra.javasteam.enums.EResult
import `in`.dragonbra.javasteam.protobufs.steamclient.SteammessagesBase.CMsgAuthTicket
import `in`.dragonbra.javasteam.protobufs.steamclient.SteammessagesClientserver.CMsgClientAuthList
import `in`.dragonbra.javasteam.protobufs.steamclient.SteammessagesClientserver.CMsgClientAuthListAck
import `in`.dragonbra.javasteam.protobufs.steamclient.SteammessagesClientserver.CMsgClientGameConnectTokens
import `in`.dragonbra.javasteam.protobufs.steamclient.SteammessagesClientserver2.CMsgClientRichPresenceUpload
import `in`.dragonbra.javasteam.protobufs.steamclient.SteammessagesClientserverLbs.CMsgClientLBSGetLBEntries
import `in`.dragonbra.javasteam.protobufs.steamclient.SteammessagesClientserverLbs.CMsgClientLBSGetLBEntriesResponse
import `in`.dragonbra.javasteam.protobufs.steamclient.SteammessagesClientserverLbs.CMsgClientLBSSetScore
import `in`.dragonbra.javasteam.protobufs.steamclient.SteammessagesClientserverLbs.CMsgClientLBSSetScoreResponse
import `in`.dragonbra.javasteam.protobufs.steamclient.SteammessagesClientserverLogin.CMsgClientLogonResponse
import `in`.dragonbra.javasteam.protobufs.steamclient.SteammessagesClientserverUserstats.CMsgClientStoreUserStats2
import `in`.dragonbra.javasteam.protobufs.steamclient.SteammessagesClientserverUserstats.CMsgClientStoreUserStatsResponse
import `in`.dragonbra.javasteam.steam.handlers.ClientMsgHandler
import `in`.dragonbra.javasteam.steam.handlers.steamapps.SteamApps
import java.io.IOException
import java.util.concurrent.CancellationException
import java.util.concurrent.CompletableFuture
import java.util.concurrent.ConcurrentHashMap
import java.util.concurrent.ConcurrentLinkedDeque
import java.util.concurrent.ExecutionException
import java.util.concurrent.TimeUnit
import java.util.concurrent.TimeoutException
import java.util.concurrent.atomic.AtomicInteger
import java.util.zip.CRC32

/** Waits for what Steam has to say. Whatever goes wrong on the way there is an [IOException]. */
internal fun <T> CompletableFuture<T>.answer(): T = try {
    get(ANSWER, TimeUnit.SECONDS)
} catch (e: ExecutionException) {
    throw IOException("Steam did not answer", e.cause)
} catch (e: TimeoutException) {
    throw IOException("Steam did not answer")
} catch (e: CancellationException) {
    throw IOException("Steam did not answer")
}

private const val ANSWER = 15L

/**
 * What a game needs of Steam's servers and the library has no whole answer for. Every call here
 * waits for the answer, and fails with an [IOException] when none comes.
 */
class SteamLetters : ClientMsgHandler() {
    private val waiting = ConcurrentHashMap<Long, CompletableFuture<IPacketMsg>>()

    /** Steam hands these out ahead; each makes one ticket. */
    private val tokens = ConcurrentLinkedDeque<ByteArray>()
    private val tickets = LinkedHashMap<Int, CMsgAuthTicket>()
    private val sequence = AtomicInteger()

    /** Steam's number for this sign-on, by which it tells apart where a save comes from. */
    @Volatile
    var instance = 0L
        private set

    override fun handleMsg(packetMsg: IPacketMsg) {
        if (packetMsg.msgType == EMsg.ClientLogOnResponse && packetMsg.isProto) {
            instance = ClientMsgProtobuf<CMsgClientLogonResponse.Builder>(CMsgClientLogonResponse::class.java, packetMsg).body.clientInstanceId
        }
        if (packetMsg.msgType == EMsg.ClientGameConnectTokens) {
            val given = ClientMsgProtobuf<CMsgClientGameConnectTokens.Builder>(CMsgClientGameConnectTokens::class.java, packetMsg).body
            given.tokensList.forEach { tokens += it.toByteArray() }
            while (tokens.size > given.maxTokensToKeep) tokens.poll()
        }
        waiting.remove(packetMsg.targetJobID)?.complete(packetMsg)
    }

    private fun <T : GeneratedMessage.Builder<T>> ask(message: ClientMsgProtobuf<T>): IPacketMsg {
        val job = client.getNextJobID()
        val answer = CompletableFuture<IPacketMsg>()
        message.sourceJobID = job
        waiting[job.value] = answer
        client.send(message)
        try {
            return answer.answer()
        } finally {
            waiting.remove(job.value)
        }
    }

    fun store(app: Int, me: Long, letter: StatsBook.Letter): StatsPost.Answer {
        val message = ClientMsgProtobuf<CMsgClientStoreUserStats2.Builder>(CMsgClientStoreUserStats2::class.java, EMsg.ClientStoreUserStats2)
        message.body.gameId = app.toLong()
        message.body.settorSteamId = me
        message.body.setteeSteamId = me
        message.body.crcStats = letter.checksum
        message.body.explicitReset = false
        for ((id, value) in letter.stats) {
            message.body.addStats(CMsgClientStoreUserStats2.Stats.newBuilder().setStatId(id).setStatValue(value))
        }
        val said = ClientMsgProtobuf<CMsgClientStoreUserStatsResponse.Builder>(CMsgClientStoreUserStatsResponse::class.java, ask(message)).body
        val refused = said.statsFailedValidationList.associate { it.statId to it.revertedStatValue }
        return StatsPost.Answer(said.eresult, said.crcStats, refused, said.statsOutOfDate)
    }

    /** [which] is Steam's number for the kind of entries; those of [users] are asked for by name. */
    fun entries(app: Int, board: Int, which: Int, first: Int, last: Int, users: List<Long>): List<Entry> {
        val message = ClientMsgProtobuf<CMsgClientLBSGetLBEntries.Builder>(CMsgClientLBSGetLBEntries::class.java, EMsg.ClientLBSGetLBEntries)
        message.protoHeader.routingAppid = app
        message.body.appId = app
        message.body.leaderboardId = board
        message.body.leaderboardDataRequest = which
        message.body.rangeStart = first
        message.body.rangeEnd = last
        message.body.addAllSteamids(users)
        val said = ClientMsgProtobuf<CMsgClientLBSGetLBEntriesResponse.Builder>(CMsgClientLBSGetLBEntriesResponse::class.java, ask(message)).body
        if (said.eresult != EResult.OK.code()) throw IOException("Steam result ${said.eresult}")
        return said.entriesList.map { one ->
            val details = Unpacked(one.details.toByteArray())
            Entry(one.steamIdUser, one.globalRank, one.score, one.ugcId, List(details.left / 4) { details.int() })
        }
    }

    fun upload(app: Int, board: Int, method: Int, score: Int, details: List<Int>): Uploaded {
        val message = ClientMsgProtobuf<CMsgClientLBSSetScore.Builder>(CMsgClientLBSSetScore::class.java, EMsg.ClientLBSSetScore)
        message.protoHeader.routingAppid = app
        message.body.appId = app
        message.body.leaderboardId = board
        message.body.score = score
        message.body.uploadScoreMethod = method
        message.body.details = ByteString.copyFrom(Packed().also { all -> details.forEach(all::int) }.done())
        val said = ClientMsgProtobuf<CMsgClientLBSSetScoreResponse.Builder>(CMsgClientLBSSetScoreResponse::class.java, ask(message)).body
        if (said.eresult != EResult.OK.code()) throw IOException("Steam result ${said.eresult}")
        return Uploaded(said.scoreChanged, said.globalRankNew, said.globalRankPrevious)
    }

    /** What friends see beside the game's name, in Valve's binary format. */
    fun presence(app: Int, all: Map<String, String>) {
        val text = Packed().byte(0).word("RP")
        for ((key, value) in all) text.byte(1).word(key).word(value)
        val message = ClientMsgProtobuf<CMsgClientRichPresenceUpload.Builder>(CMsgClientRichPresenceUpload::class.java, EMsg.ClientRichPresenceUpload)
        message.protoHeader.routingAppid = app
        message.body.richPresenceKv = ByteString.copyFrom(text.byte(END).byte(END).done())
        client.send(message)
    }

    private fun Packed.word(text: String) = raw(text.toByteArray()).byte(0)

    /**
     * A ticket by which a server can tell that this player is who they say and owns the game: one of
     * Steam's tokens with what it is for, and Steam's paper about the game behind it. It counts once
     * Steam has written it down. [service] is for tickets that a website is to look at.
     */
    fun ticket(number: Int, app: Int, service: String? = null): ByteArray {
        val paper = client.getHandler(SteamApps::class.java)!!.getAppOwnershipTicket(app).toFuture().answer()
        if (paper.result != EResult.OK) throw IOException("Steam result ${paper.result}")
        val token = tokens.poll() ?: throw IOException("Steam has given no token")
        val kind = if (service == null) FOR_SERVERS else FOR_WEBSITES
        val address = Unpacked(client.publicIP?.address?.takeIf { it.size == 4 }?.reversedArray() ?: ByteArray(4)).int()
        val front = Packed().blob(token)
            .int(FRONT).int(1).int(kind).int(address).int(0).int((System.nanoTime() / 1_000_000).toInt()).int(sequence.incrementAndGet()).done()
        val sum = CRC32().run {
            update(front)
            value.toInt()
        }
        val ticket = CMsgAuthTicket.newBuilder().setGameid(app.toLong()).setTicket(ByteString.copyFrom(front)).setTicketCrc(sum)
        // Steam takes the name of a service with its kind before it and a zero after it.
        if (!service.isNullOrEmpty()) ticket.serverSecret = ByteString.copyFrom("str:$service\u0000".toByteArray())
        synchronized(tickets) { tickets[number] = ticket.build() }
        val known = ClientMsgProtobuf<CMsgClientAuthListAck.Builder>(CMsgClientAuthListAck::class.java, ask(list())).body
        if (sum !in known.ticketCrcList) {
            synchronized(tickets) { tickets.remove(number) }
            throw IOException("Steam did not take the ticket")
        }
        val whole = Packed().raw(front).blob(paper.ticket).done()
        return if (service == null || whole.size >= WEBSITE_TICKET) whole else whole.copyOf(WEBSITE_TICKET)
    }

    fun cancel(number: Int) {
        if (synchronized(tickets) { tickets.remove(number) } == null) return
        client.send(list())
    }

    /** All tickets that count now: Steam forgets those that are not on the list. */
    private fun list(): ClientMsgProtobuf<CMsgClientAuthList.Builder> {
        val message = ClientMsgProtobuf<CMsgClientAuthList.Builder>(CMsgClientAuthList::class.java, EMsg.ClientAuthList)
        message.body.tokensLeft = tokens.size
        synchronized(tickets) {
            message.body.addAllAppIds(tickets.values.map { it.gameid.toInt() }.distinct())
            message.body.addAllTickets(tickets.values)
        }
        return message
    }

    private companion object {
        const val END = 8

        /** What is said behind the token, in bytes, and Steam's numbers for whom it is said to. */
        const val FRONT = 24
        const val FOR_SERVERS = 2
        const val FOR_WEBSITES = 5
        const val WEBSITE_TICKET = 2560
    }
}
