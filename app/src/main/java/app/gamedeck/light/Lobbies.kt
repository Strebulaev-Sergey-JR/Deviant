package app.gamedeck.light

import java.util.TreeMap

class LobbyMember(val id: Long, val name: String, val data: Map<String, String>)

/**
 * A lobby as Steam says it. [type] and [flags] are Steam's numbers; [owner] is 0 and [members] null
 * where Steam did not say, as for a lobby that was only found in a search.
 */
class LobbyInfo(
    val id: Long,
    val type: Int,
    val flags: Int,
    val owner: Long,
    val limit: Int,
    val count: Int,
    val data: Map<String, String>,
    val members: List<LobbyMember>?,
)

/** One condition of a search; [kind] and [comparison] are Steam's numbers. */
class LobbyFilter(val kind: Int, val key: String, val value: Int, val words: String, val comparison: Int)

/** What Steam says of lobbies without being asked. */
interface LobbyNews {
    fun lobby(info: LobbyInfo)
    fun joined(lobby: Long, user: Long, name: String)
    fun left(lobby: Long, user: Long)
    fun said(lobby: Long, user: Long, words: ByteArray)

    /** The connection is gone, and with it every lobby. */
    fun lost()
}

/**
 * Steam's servers for lobbies. A question is sent before the call returns, so that Steam gets them in
 * the order of the game's calls; its answer comes later, null where Steam did not give one. What
 * returns a Boolean says whether it could be sent at all.
 */
interface Matchmaking {
    fun listen(news: LobbyNews)
    fun list(filters: List<LobbyFilter>, most: Int, done: (List<LobbyInfo>?) -> Unit)
    fun create(type: Int, limit: Int, done: (outcome: Int, made: LobbyInfo?) -> Unit)
    fun join(lobby: Long, done: (response: Int, joined: LobbyInfo?) -> Unit)
    fun leave(lobby: Long)
    fun fetch(lobby: Long, done: (LobbyInfo?) -> Unit)
    fun change(lobby: Long, type: Int, flags: Int, limit: Int, data: Map<String, String>, done: (Boolean) -> Unit): Boolean
    fun changeMember(lobby: Long, data: Map<String, String>, done: (Boolean) -> Unit): Boolean
    fun own(lobby: Long, user: Long, done: (Boolean) -> Unit): Boolean
    fun invite(lobby: Long, user: Long): Boolean
    fun say(lobby: Long, words: ByteArray): Boolean
}

/**
 * The lobbies a game knows of and is in. [learn] gives the game's libraries what is so now, [tell]
 * what has happened.
 */
class Lobbies(
    private val steam: Matchmaking,
    private val me: () -> Long,
    private val learn: (section: Int, fill: Packed.() -> Unit) -> Unit,
    private val tell: (Record) -> Unit,
    private val missed: (String) -> Unit,
) : LobbyNews {
    private class Room(val id: Long) {
        var type = 0
        var flags = 0
        var owner = 0L
        var limit = 0
        var count = 0
        var data: Map<String, String> = emptyMap()
        val members = LinkedHashMap<Long, LobbyMember>()
        var inside = false
        var joinable = true

        /** Changes of ours that Steam has not answered yet: until then what it says of those is old. */
        var changing = 0
        var changingMine = 0
        var said = 0
    }

    private val rooms = HashMap<Long, Room>()

    /** Counts the games: what was asked for one that is over is not for the next. */
    private var game = 0
    private var listening = false

    init {
        steam.listen(this)
    }

    @Synchronized
    fun search(filters: List<LobbyFilter>, most: Int, answer: (Record, failed: Boolean) -> Unit) {
        val asked = game
        steam.list(filters, most) { found ->
            synchronized(this) {
                if (asked != game) return@list
                found?.forEach(::take)
                learn(FOUND) { list(found.orEmpty()) { long(it.id) } }
                val record = Records.lobbyList(found?.size ?: 0)
                answer(record, found == null)
                if (found != null) tell(record)
            }
        }
    }

    @Synchronized
    fun create(type: Int, limit: Int, answer: (Record, failed: Boolean) -> Unit) {
        val asked = game
        steam.create(type, limit) { outcome, made ->
            synchronized(this) {
                if (made != null && asked != game) return@create steam.leave(made.id)
                if (asked != game) return@create
                if (made != null) enter(made)
                val record = Records.lobbyCreated(outcome, made?.id ?: 0)
                answer(record, outcome == Outcome.NO_CONNECTION)
                tell(record)
                if (made != null) {
                    tell(Records.lobbyEntered(made.id, ENTERED))
                    tell(Records.lobbyData(made.id, made.id, true))
                    company()
                }
            }
        }
    }

    @Synchronized
    fun join(lobby: Long, answer: (Record, failed: Boolean) -> Unit) {
        val asked = game
        steam.join(lobby) { response, joined ->
            synchronized(this) {
                if (asked != game) {
                    if (response == ENTERED) steam.leave(lobby)
                    return@join
                }
                val got = response == ENTERED && joined != null
                if (got) enter(joined!!)
                val record = Records.lobbyEntered(lobby, if (got) ENTERED else if (response == ENTERED) FAILED else response)
                answer(record, false)
                tell(record)
                if (got) {
                    tell(Records.lobbyData(lobby, lobby, true))
                    company()
                }
            }
        }
    }

    @Synchronized
    fun leave(lobby: Long): Boolean {
        val room = rooms[lobby]?.takeIf { it.inside } ?: return false
        if (room.members.size > 1) joinable(lobby, true)
        steam.leave(lobby)
        out(room)
        show(room)
        return true
    }

    @Synchronized
    fun refresh(lobby: Long): Boolean {
        val asked = game
        steam.fetch(lobby) { info ->
            synchronized(this) {
                if (asked != game) return@fetch
                if (info != null) take(info)
                tell(Records.lobbyData(lobby, lobby, info != null))
            }
        }
        return true
    }

    /** Sets one value of a lobby's data, or with null takes it away. Only its owner may. */
    @Synchronized
    fun data(lobby: Long, key: String, value: String?): Boolean {
        if (!fits(key, value)) return false
        return change(lobby) { data = sorted(data).apply { if (value == null) remove(key) else put(key, value) } }
    }

    @Synchronized
    fun memberData(lobby: Long, key: String, value: String): Boolean {
        val room = rooms[lobby]?.takeIf { it.inside } ?: return false
        val mine = room.members[me()] ?: return false
        if (!fits(key, value)) return false
        if (mine.data[key] == value) return true
        val data = sorted(mine.data).apply { put(key, value) }
        val asked = game
        val sent = steam.changeMember(lobby, data) { done ->
            synchronized(this) {
                if (asked != game) return@changeMember
                room.changingMine--
                if (done) tell(Records.lobbyData(lobby, mine.id, true)) else refresh(lobby)
            }
        }
        if (!sent) return false
        room.changingMine++
        room.members[mine.id] = LobbyMember(mine.id, mine.name, data)
        show(room)
        return true
    }

    @Synchronized
    fun type(lobby: Long, type: Int) = change(lobby) { this.type = type }

    @Synchronized
    fun limit(lobby: Long, limit: Int) = limit in 1..MOST && change(lobby) { this.limit = limit }

    /**
     * Steam has no other way here to shut a lobby than to leave no place in it: while it is not to
     * be joined, Steam is told a limit of as many as are in it.
     */
    @Synchronized
    fun joinable(lobby: Long, joinable: Boolean) = change(lobby) { this.joinable = joinable }

    @Synchronized
    fun owner(lobby: Long, user: Long): Boolean {
        val room = mine(lobby) ?: return false
        if (user !in room.members) return false
        joinable(lobby, true)
        val asked = game
        return steam.own(lobby, user) { done ->
            synchronized(this) {
                if (asked != game || !done) return@own
                room.owner = user
                show(room)
                tell(Records.lobbyData(lobby, lobby, true))
            }
        }
    }

    @Synchronized
    fun invite(lobby: Long, user: Long) = rooms[lobby]?.inside == true && steam.invite(lobby, user)

    @Synchronized
    fun say(lobby: Long, words: ByteArray) = rooms[lobby]?.inside == true && words.size in 1..LONGEST_WORDS && steam.say(lobby, words)

    /** A P2P socket of the game waits for others, which nothing here can bring to it. */
    @Synchronized
    fun listening(open: Boolean) {
        listening = open
        company()
    }

    /** The game is over. */
    @Synchronized
    fun clear() {
        rooms.values.filter { it.inside }.forEach { leave(it.id) }
        game++
        listening = false
        rooms.clear()
    }

    @Synchronized
    override fun lobby(info: LobbyInfo) {
        if (info.id in rooms) take(info)
    }

    @Synchronized
    override fun joined(lobby: Long, user: Long, name: String) {
        val room = rooms[lobby]?.takeIf { it.inside } ?: return
        if (user in room.members) return
        room.members[user] = LobbyMember(user, name, emptyMap())
        room.count = room.members.size
        show(room)
        tell(Records.lobbyMembers(lobby, user, CAME))
        company()
        shut(room)
    }

    @Synchronized
    override fun left(lobby: Long, user: Long) {
        val room = rooms[lobby]?.takeIf { it.inside } ?: return
        if (user == me()) {
            out(room)
            show(room)
            return tell(Records.lobbyKicked(lobby, false))
        }
        if (room.members.remove(user) == null) return
        room.count = room.members.size
        show(room)
        tell(Records.lobbyMembers(lobby, user, WENT))
        shut(room)
    }

    @Synchronized
    override fun said(lobby: Long, user: Long, words: ByteArray) {
        val room = rooms[lobby]?.takeIf { it.inside } ?: return
        val number = room.said++
        learn(SAID) { long(lobby).int(number).long(user).blob(words) }
        tell(Records.lobbySaid(lobby, user, number))
    }

    @Synchronized
    override fun lost() {
        for (room in rooms.values.filter { it.inside }) {
            out(room)
            show(room)
            tell(Records.lobbyKicked(room.id, true))
        }
    }

    private fun mine(lobby: Long) = rooms[lobby]?.takeIf { it.inside && it.owner == me() }

    private fun change(lobby: Long, what: Room.() -> Unit): Boolean {
        val room = mine(lobby) ?: return false
        val before = listOf(room.type, room.limit, room.joinable, room.data)
        room.what()
        if (listOf(room.type, room.limit, room.joinable, room.data) == before) return true
        val sent = push(room)
        if (!sent) {
            room.type = before[0] as Int
            room.limit = before[1] as Int
            room.joinable = before[2] as Boolean
            @Suppress("UNCHECKED_CAST")
            room.data = before[3] as Map<String, String>
        }
        show(room)
        return sent
    }

    /** Sends Steam all of a lobby as its owner wants it. */
    private fun push(room: Room): Boolean {
        val asked = game
        val limit = if (room.joinable) room.limit else room.count
        val sent = steam.change(room.id, room.type, room.flags, limit, room.data) { done ->
            synchronized(this) {
                if (asked != game) return@change
                room.changing--
                if (done) tell(Records.lobbyData(room.id, room.id, true)) else refresh(room.id)
            }
        }
        if (sent) room.changing++
        return sent
    }

    private fun shut(room: Room) {
        if (!room.joinable && room.owner == me()) push(room)
    }

    private fun enter(info: LobbyInfo) {
        val room = rooms.getOrPut(info.id) { Room(info.id) }
        room.inside = false
        room.joinable = true
        room.members.clear()
        take(info)
        room.inside = true
        // Whether Steam listed the player or not, they are in it now.
        room.members.getOrPut(me()) { LobbyMember(me(), "", emptyMap()) }
        room.count = room.members.size
        show(room)
    }

    private fun out(room: Room) {
        room.inside = false
        room.joinable = true
        room.owner = 0
        room.members.clear()
    }

    /** Takes over what Steam says, and tells the game what that changes in a lobby it is in. */
    private fun take(info: LobbyInfo) {
        val room = rooms.getOrPut(info.id) { Room(info.id) }
        val news = ArrayList<Record>()
        val before = listOf(room.type, room.owner, room.limit, room.data)
        if (info.owner != 0L) room.owner = info.owner
        // Only the owner shuts a lobby.
        if (room.owner != me()) room.joinable = true
        if (room.changing == 0) {
            room.type = info.type
            room.flags = info.flags
            // While it is shut, Steam's limit is not the game's.
            if (room.joinable || !room.inside) room.limit = info.limit
            room.data = sorted(info.data)
        }
        val there = info.members?.takeIf { it.isNotEmpty() }
        val count = room.members.size
        if (there != null) {
            val ids = there.map { it.id }.toSet()
            for (gone in room.members.keys.filter { it !in ids }) {
                room.members.remove(gone)
                if (room.inside) news += Records.lobbyMembers(room.id, gone, WENT)
            }
            for (one in there) {
                val had = room.members[one.id]
                if (had != null && one.id == me() && room.changingMine > 0) continue
                room.members[one.id] = LobbyMember(one.id, one.name, sorted(one.data))
                if (!room.inside) continue
                if (had == null) news += Records.lobbyMembers(room.id, one.id, CAME)
                else if (had.data != room.members.getValue(one.id).data) news += Records.lobbyData(room.id, one.id, true)
            }
        }
        room.count = if (room.inside && room.members.isNotEmpty()) room.members.size else info.count
        show(room)
        if (!room.inside) return
        if (listOf(room.type, room.owner, room.limit, room.data) != before) tell(Records.lobbyData(room.id, room.id, true))
        news.forEach(tell)
        company()
        if (room.members.size != count) shut(room)
    }

    private fun company() {
        // Valve's client brings them: the game gets it from its next start on.
        if (listening && rooms.values.any { it.inside && it.members.size > 1 }) missed("NetworkingSockets::ConnectionFromLobby")
    }

    private fun show(room: Room) = learn(LOBBY) {
        long(room.id).flag(room.inside).long(room.owner).int(room.limit).int(room.count)
        list(room.data.entries) { text(it.key).text(it.value) }
        list(room.members.values) { one -> long(one.id).text(one.name).list(one.data.entries) { text(it.key).text(it.value) } }
    }

    /** Steam does not tell letters of a name's two sizes apart. */
    private fun sorted(data: Map<String, String>) = TreeMap<String, String>(String.CASE_INSENSITIVE_ORDER).apply { putAll(data) }

    private fun fits(key: String, value: String?) =
        key.isNotEmpty() && key.toByteArray().size <= LONGEST_KEY && (value == null || value.toByteArray().size < LONGEST_VALUE)

    companion object {
        // Sections, as in native/steam/src/steam.h.
        const val LOBBY = 12
        const val FOUND = 13
        const val SAID = 14

        /** Steam's numbers for how joining ended, and for how somebody's presence changed. */
        const val ENTERED = 1
        const val FAILED = 5
        const val CAME = 1
        const val WENT = 2

        /** As Steam limits them. */
        const val MOST = 250
        private const val LONGEST_KEY = 255
        private const val LONGEST_VALUE = 8192
        private const val LONGEST_WORDS = 4096
    }
}
