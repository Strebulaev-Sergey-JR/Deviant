import app.gamedeck.light.LobbyFilter
import app.gamedeck.light.LobbyInfo
import app.gamedeck.light.LobbyMember
import app.gamedeck.light.LobbyNews
import app.gamedeck.light.Matchmaking
import app.gamedeck.light.Outcome

/**
 * Stands for Steam's servers as far as lobbies go. [later] is how long they take, [data] what is in
 * the one lobby that somebody else has made.
 */
class FakeLobbies(private val me: Long, private val later: (() -> Unit) -> Unit) : Matchmaking {
    lateinit var news: LobbyNews
    val asked = ArrayList<String>()
    var filters = emptyList<LobbyFilter>()
    var mine: LobbyInfo? = null
    var online = true

    override fun listen(news: LobbyNews) {
        this.news = news
    }

    private fun theirs(members: List<LobbyMember>?) = LobbyInfo(THEIRS, 2, 0, FRIEND, 4, members?.size ?: 1, mapOf("name" to "Theirs"), members)

    override fun list(filters: List<LobbyFilter>, most: Int, done: (List<LobbyInfo>?) -> Unit) {
        this.filters = filters
        asked += "list $most"
        later { done(if (online) listOf(theirs(null)) else null) }
    }

    override fun create(type: Int, limit: Int, done: (Int, LobbyInfo?) -> Unit) {
        asked += "create $type $limit"
        val made = LobbyInfo(MINE, type, 0, me, limit, 1, emptyMap(), listOf(LobbyMember(me, "Me", emptyMap())))
        later {
            if (online) mine = made
            done(if (online) Outcome.OK else Outcome.NO_CONNECTION, made.takeIf { online })
        }
    }

    override fun join(lobby: Long, done: (Int, LobbyInfo?) -> Unit) {
        asked += "join $lobby"
        val there = theirs(listOf(LobbyMember(FRIEND, "Gabe", mapOf("ready" to "1")), LobbyMember(me, "Me", emptyMap())))
        later { if (lobby == THEIRS) done(1, there) else done(2, null) }
    }

    override fun leave(lobby: Long) {
        asked += "leave $lobby"
    }

    override fun fetch(lobby: Long, done: (LobbyInfo?) -> Unit) {
        asked += "fetch $lobby"
        later { done(if (lobby == THEIRS) theirs(null) else mine) }
    }

    override fun change(lobby: Long, type: Int, flags: Int, limit: Int, data: Map<String, String>, done: (Boolean) -> Unit): Boolean {
        if (!online) return false
        asked += "change $type $limit ${data.toSortedMap()}"
        later { done(true) }
        return true
    }

    override fun changeMember(lobby: Long, data: Map<String, String>, done: (Boolean) -> Unit): Boolean {
        asked += "member ${data.toSortedMap()}"
        later { done(true) }
        return true
    }

    override fun own(lobby: Long, user: Long, done: (Boolean) -> Unit): Boolean {
        asked += "own $user"
        later { done(true) }
        return true
    }

    override fun invite(lobby: Long, user: Long): Boolean {
        asked += "invite $user"
        return online
    }

    /** Steam gives what is said to everybody in the lobby, the one who says it too. */
    override fun say(lobby: Long, words: ByteArray): Boolean {
        asked += "say ${String(words)}"
        later { news.said(lobby, me, words) }
        return true
    }

    companion object {
        const val MINE = 109775240917770001L
        const val THEIRS = 109775240917770002L
    }
}
