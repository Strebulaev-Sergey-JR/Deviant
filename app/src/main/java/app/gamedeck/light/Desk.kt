package app.gamedeck.light

import java.io.Closeable
import java.io.DataInputStream
import java.io.EOFException
import java.io.IOException
import java.net.InetAddress
import java.net.ServerSocket
import java.net.Socket
import java.security.MessageDigest
import java.security.SecureRandom
import java.util.concurrent.CopyOnWriteArrayList
import java.util.concurrent.atomic.AtomicInteger
import java.util.concurrent.atomic.AtomicLong
import kotlin.concurrent.thread

/**
 * Where the libraries a game loads as Steam's come to with their questions. Only this phone reaches
 * it, and only who knows the secret that the game is started with is answered. [left] hears that the
 * last program of the game has gone.
 */
class Desk(private val source: Source, private val left: () -> Unit = {}) : Closeable {
    private val server = ServerSocket(0, 8, InetAddress.getByAddress(byteArrayOf(127, 0, 0, 1)))
    private val secret = ByteArray(16).also { SecureRandom().nextBytes(it) }.joinToString("") { "%02x".format(it) }
    private val lines = CopyOnWriteArrayList<Line>()
    private val lastPicture = AtomicInteger()
    private val lastEntries = AtomicLong()
    private val lastTicket = AtomicInteger()

    private val lobbies = Lobbies(source.lobbies, { source.player().id }, ::learnAll, ::tell, source::missed)

    /** What the game is told in its variable GAMEDECK_STEAM. */
    val address = "${server.localPort}:$secret"

    /** Whether any game is connected now. */
    val busy get() = lines.isNotEmpty()

    init {
        thread(name = "steam-desk", isDaemon = true) {
            try {
                while (true) {
                    val socket = server.accept()
                    thread(name = "steam-line", isDaemon = true) { serve(socket) }
                }
            } catch (e: IOException) {
                // Closed: the game is over.
            }
        }
    }

    private fun serve(socket: Socket) {
        socket.use {
            try {
                socket.tcpNoDelay = true
                // Whoever says nothing or the wrong thing is not a game.
                socket.soTimeout = GREETING
                val input = DataInputStream(socket.getInputStream().buffered())
                if (!greeted(message(input))) return
                socket.soTimeout = 0
                val line = Line(socket)
                source.ready()
                // Who plays comes before all else, or what follows is taken for somebody else's.
                line.player()
                lines += line
                try {
                    line.begin()
                    while (true) line.take(message(input))
                } finally {
                    lines -= line
                    line.over()
                    if (!busy) {
                        lobbies.clear()
                        left()
                    }
                }
            } catch (e: EOFException) {
                // The game has ended.
            } catch (e: IOException) {
                // Or was ended.
            }
        }
    }

    private fun greeted(message: Unpacked): Boolean {
        if (message.byte() != HELLO || message.int() != PROTOCOL) return false
        return MessageDigest.isEqual(message.text().toByteArray(), secret.toByteArray())
    }

    private fun message(input: DataInputStream): Unpacked {
        val size = Integer.reverseBytes(input.readInt())
        if (size !in 1..LARGEST) throw IOException("Not a message")
        return Unpacked(ByteArray(size).also(input::readFully))
    }

    fun tell(record: Record) = lines.forEach { it.tell(record) }
    private fun learnAll(section: Int, fill: Packed.() -> Unit) = lines.forEach { it.learn(section, fill) }
    fun playerChanged() = lines.forEach { it.player() }
    fun peopleChanged() = lines.forEach { it.people() }
    fun statsChanged() = lines.forEach {
        it.stats()
        it.tell(Records.statsReceived(source.game().id, Outcome.OK, source.player().id))
    }

    /** Steam has said whether it has what the game stored, and which achievements are new by that. */
    fun stored(outcome: Int, unlocked: List<String>) {
        val app = source.game().id
        for (name in unlocked) tell(Records.achievementStored(app, name))
        tell(Records.statsStored(app, outcome))
    }

    override fun close() {
        server.close()
        lines.forEach { it.close() }
    }

    /** One program of the game. */
    private inner class Line(private val socket: Socket) {
        /** This program's tickets, by its numbers for them. */
        private val tickets = HashMap<Int, Int>()

        fun begin() {
            game()
            stats()
            people()
            learn(WORKSHOP) { list(source.workshop()) { long(it.id).int(it.state).long(it.size).text(it.folder).int(it.time) } }
            send(READY) {}
        }

        fun close() = try {
            socket.close()
        } catch (e: IOException) {
            // Closed already.
        }

        fun over() = synchronized(tickets) {
            tickets.values.forEach(source::cancelTicket)
            tickets.clear()
        }

        private fun send(kind: Int, fill: Packed.() -> Unit) {
            val body = Packed().byte(kind).apply(fill).done()
            val whole = Packed().blob(body).done()
            try {
                synchronized(this) { socket.getOutputStream().write(whole) }
            } catch (e: IOException) {
                // The reader hears of it too, and ends this line.
            }
        }

        fun learn(section: Int, fill: Packed.() -> Unit) = send(LEARN) { short(section).fill() }
        fun tell(record: Record) = send(TELL) { int(record.id).raw(record.data) }

        /** The answer to [call], or that there is none to be had. */
        private fun finish(call: Long, record: Record, failed: Boolean = false) =
            send(FINISH) { long(call).int(record.id).flag(failed).raw(record.data) }

        fun player() = source.player().let {
            learn(PLAYER) {
                long(it.id).flag(it.online).text(it.name).text(it.country).long(it.time).int(it.state)
                flag(it.behindNat).flag(it.cloud)
            }
        }

        private fun game() = source.game().let {
            learn(GAME) {
                int(it.id).int(it.build).text(it.language).text(it.languages.joinToString(",")).text(it.shown)
                text(it.folder).text(it.saves).text(it.data).long(it.room).list(it.unsent) { name -> text(name) }
                long(it.owner).int(it.bought).flag(it.owned).flag(it.freeWeekend)
                list(it.additions) { one -> int(one.id).text(one.name).flag(one.owned).flag(one.installed) }
                list(it.depots) { depot -> int(depot) }
                list(it.others) { app -> int(app) }
            }
        }

        fun people() = source.people().let {
            learn(PEOPLE) {
                list(it.friends) { one -> long(one.id).int(one.relation).int(one.state).long(one.playing).text(one.name).text(one.nickname) }
                list(it.clans) { clan -> long(clan.id).text(clan.name).text(clan.tag) }
            }
        }

        fun stats() {
            val book = source.stats
            val language = source.game().language
            fun words(tree: Tree?, plain: String) =
                tree?.text(language)?.ifEmpty { null } ?: tree?.text("english")?.ifEmpty { null } ?: tree?.texts?.values?.firstOrNull() ?: plain
            synchronized(book) {
                learn(STATS) {
                    long(source.player().id).flag(book.known)
                    list(book.numbers) { text(it.name).flag(it.real).int(book.value(it)) }
                    list(book.achievements) {
                        text(it.name).flag(book.got(it)).int(book.time(it)).text(words(it.titles, it.title)).text(words(it.words, it.description))
                        flag(it.hidden).flag(it.limits != null).flag(it.limits?.real == true).int(it.limits?.least ?: 0).int(it.limits?.most ?: 0)
                    }
                }
            }
        }

        fun take(message: Unpacked) {
            when (message.byte()) {
                ASKED -> asked(message.short(), message.long(), message.int(), message)
                STORE -> {
                    source.stats.store(message.list { text() to int() }, message.list { Triple(text(), flag(), int()) })
                    source.statsChanged()
                }
                RESET -> {
                    source.stats.reset(message.flag())
                    lines.forEach { it.stats() }
                    source.statsChanged()
                }
                MISSED -> source.missed(message.text())
                WANTED_USER -> person(message.long())
                PRESENCE -> source.presence(message.list { text() to text() }.toMap())
                WANTED_PICTURE -> picture(message.text())
            }
        }

        private fun person(user: Long) = source.person(user) { found ->
            if (found == null) return@person
            learn(OTHERS) { list(listOf(found)) { long(it.id).text(it.name).int(it.state).long(it.playing) } }
            tell(Records.person(user, NAME))
        }

        private fun picture(key: String) {
            val app = source.game().id
            val rest = key.substringAfter(' ')
            if (key.startsWith("avatar ")) {
                val user = rest.substringAfter(' ').toLongOrNull() ?: return
                source.avatar(user, rest[0]) { found ->
                    val number = paint(key, found)
                    if (found != null) tell(Records.avatar(user, number, found.width, found.height))
                }
            } else {
                source.icon(key) { found -> tell(Records.icon(app, rest, key.startsWith("icon "), paint(key, found))) }
            }
        }

        /** Hands over a picture and gives its number, or 0 where there is none. */
        private fun paint(key: String, picture: Picture?): Int {
            if (picture == null) return 0
            val number = lastPicture.incrementAndGet()
            learn(PICTURE) { int(number).text(key).int(picture.width).int(picture.height).blob(picture.colours) }
            return number
        }

        private fun asked(what: Int, call: Long, turn: Int, body: Unpacked) {
            val app = source.game().id
            when (what) {
                SESSION_TICKET -> {
                    val mine = body.int()
                    val number = keep(mine)
                    source.sessionTicket(number) { outcome, data ->
                        send(ANSWER) { int(turn).raw(data ?: ByteArray(0)) }
                        if (data != null) tell(Records.sessionTicket(mine, outcome)) else forget(mine)
                    }
                }
                WEB_TICKET -> {
                    val mine = body.int()
                    source.webTicket(keep(mine), body.text()) { outcome, data ->
                        if (data == null) forget(mine)
                        tell(Records.webTicket(mine, outcome, data ?: ByteArray(0)))
                    }
                }
                CANCEL_TICKET -> forget(body.int())
                ENCRYPTED_TICKET -> source.encryptedTicket(body.blob()) { outcome, data ->
                    if (data != null) learn(SEALED) { blob(data) }
                    finish(call, Records.encryptedTicket(outcome), failed = outcome == Outcome.NO_CONNECTION)
                }
                PLAYERS_NOW -> source.playersNow { finish(call, Records.playersNow(it), failed = it == null) }
                FIND_BOARD -> source.board(body.text(), body.flag(), body.int(), body.int()) { outcome, found ->
                    if (found != null) board(found)
                    finish(call, Records.boardFound(found?.id ?: 0), failed = outcome == Outcome.NO_CONNECTION)
                }
                ENTRIES_BETWEEN -> entries(call, body.long(), body.int(), body.int(), body.int(), emptyList())
                ENTRIES_OF -> entries(call, body.long(), OF_USERS, 0, 0, body.list { long() })
                UPLOAD -> {
                    val board = body.long()
                    val method = body.int()
                    val score = body.int()
                    source.upload(board, method, score, body.list { int() }) {
                        val record = Records.scoreUploaded(board, score, it?.changed == true, it?.now ?: 0, it?.before ?: 0, it != null)
                        finish(call, record, failed = it == null)
                    }
                }
                SHARES -> source.shares { all ->
                    if (all != null) learn(SHARED) { list(all.sortedByDescending { it.percent }) { text(it.name).float(it.percent) } }
                    finish(call, Records.sharesReady(app, if (all != null) Outcome.OK else Outcome.FAIL))
                }
                STATS_OF -> {
                    val user = body.long()
                    source.statsOf(user) { found ->
                        if (found != null) glance(user, found)
                        finish(call, Records.statsReceived(app, if (found != null) Outcome.OK else Outcome.FAIL, user))
                    }
                }
                LOBBY_LIST -> {
                    val most = body.int()
                    val filters = body.list { LobbyFilter(int(), text(), int(), text(), int()) }
                    lobbies.search(filters, most) { record, failed -> finish(call, record, failed) }
                }
                LOBBY_CREATE -> lobbies.create(body.int(), body.int()) { record, failed -> finish(call, record, failed) }
                LOBBY_JOIN -> lobbies.join(body.long()) { record, failed -> finish(call, record, failed) }
                LOBBY_DO -> {
                    val done = lobbyDo(body.byte(), body.long(), body)
                    send(ANSWER) { int(turn).flag(done) }
                }
                LISTENING -> lobbies.listening(body.flag())
                else -> finish(call, Record(0, ByteArray(0)), failed = true)
            }
        }

        private fun lobbyDo(what: Int, lobby: Long, body: Unpacked) = when (what) {
            LEAVE -> lobbies.leave(lobby)
            REFRESH -> lobbies.refresh(lobby)
            SET_DATA -> lobbies.data(lobby, body.text(), body.text())
            DELETE_DATA -> lobbies.data(lobby, body.text(), null)
            SET_MEMBER_DATA -> lobbies.memberData(lobby, body.text(), body.text())
            SET_TYPE -> lobbies.type(lobby, body.int())
            SET_JOINABLE -> lobbies.joinable(lobby, body.flag())
            SET_LIMIT -> lobbies.limit(lobby, body.int())
            SET_OWNER -> lobbies.owner(lobby, body.long())
            INVITE -> lobbies.invite(lobby, body.long())
            SAY -> lobbies.say(lobby, body.blob())
            else -> false
        }

        private fun keep(mine: Int) = lastTicket.incrementAndGet().also { synchronized(tickets) { tickets[mine] = it } }
        private fun forget(mine: Int) = synchronized(tickets) { tickets.remove(mine) }?.let(source::cancelTicket) ?: Unit

        private fun board(board: Board) = learn(BOARD) { long(board.id).text(board.name).int(board.count).int(board.order).int(board.kind) }

        private fun entries(call: Long, board: Long, which: Int, first: Int, last: Int, users: List<Long>) =
            source.entries(board, which, first, last, users) { found ->
                if (found == null) return@entries finish(call, Records.entriesReady(board, 0, 0), failed = true)
                val number = lastEntries.incrementAndGet()
                learn(ENTRIES) {
                    long(number).list(found) { one ->
                        long(one.user).int(one.rank).int(one.score).long(one.attached).list(one.details) { int(it) }
                    }
                }
                finish(call, Records.entriesReady(board, number, found.size))
            }

        private fun glance(user: Long, found: Glance) = learn(STATS) {
            long(user).flag(true)
            list(found.numbers) { (name, real, bits) -> text(name).flag(real).int(bits) }
            list(found.achievements) { (name, time) ->
                text(name).flag(true).int(time).text("").text("").flag(false).flag(false).flag(false).int(0).int(0)
            }
        }
    }

    private companion object {
        const val PROTOCOL = 1
        const val LARGEST = 16 shl 20
        const val GREETING = 5_000
        const val NAME = 1

        /** Which entries of a leaderboard: Steam's number for those of certain players. */
        const val OF_USERS = 3

        // What a library says. The numbers are those in native/steam/src/steam.h.
        const val HELLO = 1
        const val ASKED = 2
        const val STORE = 3
        const val RESET = 4
        const val MISSED = 5
        const val WANTED_USER = 6
        const val PRESENCE = 7
        const val WANTED_PICTURE = 8

        // What it is told.
        const val READY = 1
        const val TELL = 2
        const val FINISH = 3
        const val ANSWER = 4
        const val LEARN = 5

        const val PLAYER = 1
        const val GAME = 2
        const val STATS = 3
        const val PEOPLE = 4
        const val PICTURE = 5
        const val BOARD = 6
        const val ENTRIES = 7
        const val SHARED = 8
        const val SEALED = 9
        const val WORKSHOP = 10
        const val OTHERS = 11

        const val SESSION_TICKET = 1
        const val WEB_TICKET = 2
        const val CANCEL_TICKET = 3
        const val ENCRYPTED_TICKET = 4
        const val PLAYERS_NOW = 5
        const val FIND_BOARD = 6
        const val ENTRIES_BETWEEN = 7
        const val ENTRIES_OF = 8
        const val UPLOAD = 9
        const val SHARES = 10
        const val STATS_OF = 11
        const val LOBBY_LIST = 12
        const val LOBBY_CREATE = 13
        const val LOBBY_JOIN = 14
        const val LOBBY_DO = 15
        const val LISTENING = 16

        // What a library has done to a lobby, as in native/steam/src/matchmaking.cpp.
        const val LEAVE = 1
        const val REFRESH = 2
        const val SET_DATA = 3
        const val DELETE_DATA = 4
        const val SET_MEMBER_DATA = 5
        const val SET_TYPE = 6
        const val SET_JOINABLE = 7
        const val SET_LIMIT = 8
        const val SET_OWNER = 9
        const val INVITE = 10
        const val SAY = 11
    }
}
