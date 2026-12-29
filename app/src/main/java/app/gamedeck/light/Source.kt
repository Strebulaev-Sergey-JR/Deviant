package app.gamedeck.light

/** The player as Steam knows them. [state] is Steam's number for online, away and so on. */
class Player(
    val id: Long,
    val online: Boolean,
    val name: String,
    val country: String,
    /** Steam's clock, in Unix seconds. */
    val time: Long,
    val state: Int,
    val behindNat: Boolean,
    val cloud: Boolean,
)

/** Something bought for a game, which Steam counts as an app of its own. */
class Addition(val id: Int, val name: String, val owned: Boolean, val installed: Boolean)

class PlayedGame(
    val id: Int,
    val build: Int,
    val language: String,
    val languages: List<String>,
    /** The language Steam itself is shown in. */
    val shown: String,
    /** As Windows knows them: the game's own folder, its saves in Steam's cloud, and its other data. */
    val folder: String,
    val saves: String,
    val data: String,
    /** How much of Steam's cloud it may fill, or 0. */
    val room: Long,
    val unsent: List<String>,
    val owner: Long,
    /** When it was bought, in Unix seconds. */
    val bought: Int,
    val owned: Boolean,
    val freeWeekend: Boolean,
    val additions: List<Addition>,
    val depots: List<Int>,
    /** What else the account owns. */
    val others: Collection<Int>,
)

/** [relation] and [state] are Steam's numbers; [playing] is the game somebody plays, or 0. */
class Person(val id: Long, val name: String, val nickname: String, val relation: Int, val state: Int, val playing: Long)
class Clan(val id: Long, val name: String, val tag: String)
class People(val friends: List<Person>, val clans: List<Clan>)

class Picture(val width: Int, val height: Int, val colours: ByteArray)
class Board(val id: Long, val name: String, val count: Int, val order: Int, val kind: Int)
class Entry(val user: Long, val rank: Int, val score: Int, val attached: Long, val details: List<Int>)
class Uploaded(val changed: Boolean, val now: Int, val before: Int)
class Share(val name: String, val percent: Float)

/** Something chosen in Steam's workshop; [state] is a sum of Steam's bits: 1 chosen, 4 installed, 8 out of date. */
class WorkshopItem(val id: Long, val state: Int, val size: Long, val folder: String, val time: Int)

/** Somebody's stats, for looking at only: every number, and the achievements that are reached with when. */
class Glance(val numbers: List<Triple<String, Boolean, Int>>, val achievements: List<Pair<String, Int>>)

/**
 * Where the answers to a game come from: Steam's servers, through the app that is signed in to them.
 * Whatever takes long is answered later through a function given with the question, from any thread;
 * null then means that Steam did not say.
 */
interface Source {
    /** Waits until all a game asks for at its start is known, or it is certain that it will not be. */
    fun ready()

    fun player(): Player
    fun game(): PlayedGame
    fun people(): People
    fun workshop(): List<WorkshopItem>
    val stats: StatsBook
    val lobbies: Matchmaking

    fun sessionTicket(ticket: Int, done: (outcome: Int, data: ByteArray?) -> Unit)
    fun webTicket(ticket: Int, service: String, done: (outcome: Int, data: ByteArray?) -> Unit)
    fun cancelTicket(ticket: Int)
    fun encryptedTicket(data: ByteArray, done: (outcome: Int, data: ByteArray?) -> Unit)

    fun playersNow(done: (Int?) -> Unit)
    fun board(name: String, create: Boolean, order: Int, kind: Int, done: (outcome: Int, found: Board?) -> Unit)
    fun entries(board: Long, which: Int, first: Int, last: Int, users: List<Long>, done: (List<Entry>?) -> Unit)
    fun upload(board: Long, method: Int, score: Int, details: List<Int>, done: (Uploaded?) -> Unit)
    fun shares(done: (List<Share>?) -> Unit)
    fun statsOf(user: Long, done: (Glance?) -> Unit)

    /** The game has changed [stats], which are kept already. */
    fun statsChanged()

    fun person(user: Long, done: (Person?) -> Unit)
    fun avatar(user: Long, size: Char, done: (Picture?) -> Unit)
    fun icon(name: String, done: (Picture?) -> Unit)
    fun presence(all: Map<String, String>)

    /** The game has asked for [what], which a light Steam has no answer to. */
    fun missed(what: String)
}
