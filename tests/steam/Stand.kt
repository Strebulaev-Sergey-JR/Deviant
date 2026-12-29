import app.gamedeck.light.Addition
import app.gamedeck.light.Board
import app.gamedeck.light.Clan
import app.gamedeck.light.Desk
import app.gamedeck.light.Entry
import app.gamedeck.light.Glance
import app.gamedeck.light.Outcome
import app.gamedeck.light.People
import app.gamedeck.light.Person
import app.gamedeck.light.Picture
import app.gamedeck.light.PlayedGame
import app.gamedeck.light.Player
import app.gamedeck.light.Share
import app.gamedeck.light.Source
import app.gamedeck.light.StatsBook
import app.gamedeck.light.StatsPost
import app.gamedeck.light.Uploaded
import app.gamedeck.light.WorkshopItem
import java.io.File
import java.util.concurrent.CopyOnWriteArrayList
import java.util.concurrent.Executors
import kotlin.concurrent.thread
import kotlin.system.exitProcess

const val ME = 76561197972611406L
const val FRIEND = 76561197960287930L
const val GAME = 12340

/** Stands in the place of the app and of Steam's servers, for native/steam/test/game.cpp. */
class Stand(folder: File) : Source {
    private val clock = Executors.newSingleThreadScheduledExecutor { thread(start = false, isDaemon = true, block = it::run) }
    override val stats = StatsBook(File(folder, "stats"), GAME)
    val letters = CopyOnWriteArrayList<StatsBook.Letter>()
    val missing = CopyOnWriteArrayList<String>()
    @Volatile var shown = emptyMap<String, String>()
    @Volatile var cancelled = 0
    lateinit var desk: Desk

    private val post = StatsPost(
        stats, clock,
        send = { letter, done -> later { letters += letter; done(StatsPost.Answer(Outcome.OK, letter.checksum + 1)) } },
        refresh = { done -> done(true) },
        stored = { outcome, unlocked -> desk.stored(outcome, unlocked) },
    )

    init {
        stats.take(SCHEMA, 100, mapOf(1 to 7, 2 to 1.5f.toRawBits(), 3 to 1), mapOf(3 to listOf(1_500_000_000, 0, 0)))
    }

    /** Steam's servers are far away. */
    private fun later(what: () -> Unit) = clock.schedule(what, 50, java.util.concurrent.TimeUnit.MILLISECONDS)

    override val lobbies = FakeLobbies(ME) { later(it) }

    override fun ready() = Thread.sleep(200)
    override fun player() = Player(ME, true, "Pl\u00e4yer One", "DE", System.currentTimeMillis() / 1000, 1, false, true)
    override fun game() = PlayedGame(
        GAME, 777, "english", listOf("english", "german"), "english", "C:\\game", "C:\\saves", "C:\\data", 1_000_000, emptyList(), ME, 1_400_000_000,
        true, false, listOf(Addition(12341, "First", true, true), Addition(12342, "Second", false, false)), listOf(12345), listOf(400),
    )
    override fun people() = People(
        listOf(Person(FRIEND, "Gabe", "", 3, 1, 0), Person(FRIEND + 1, "Other", "Nick", 3, 0, 0), Person(FRIEND + 2, "Blocked", "", 1, 0, 0)),
        listOf(Clan(103582791429521408, "Group", "GRP")),
    )
    override fun workshop() = listOf(WorkshopItem(5555, 5, 42, "C:\\workshop\\5555", 1_600_000_000))

    override fun sessionTicket(ticket: Int, done: (Int, ByteArray?) -> Unit) {
        later { done(Outcome.OK, ByteArray(234) { if (it == 0) 20 else it.toByte() }) }
    }
    override fun webTicket(ticket: Int, service: String, done: (Int, ByteArray?) -> Unit) {
        later { done(if (service == "service") Outcome.OK else Outcome.FAIL, ByteArray(100)) }
    }
    override fun cancelTicket(ticket: Int) {
        cancelled++
    }
    override fun encryptedTicket(data: ByteArray, done: (Int, ByteArray?) -> Unit) {
        later { done(Outcome.OK, ByteArray(50) { it.toByte() }) }
    }

    override fun playersNow(done: (Int?) -> Unit) {
        later { done(4321) }
    }
    override fun board(name: String, create: Boolean, order: Int, kind: Int, done: (Int, Board?) -> Unit) {
        later { if (name == "Fastest") done(Outcome.OK, Board(99, name, 2, 1, 2)) else done(Outcome.FAIL, null) }
    }
    override fun entries(board: Long, which: Int, first: Int, last: Int, users: List<Long>, done: (List<Entry>?) -> Unit) {
        later { done(listOf(Entry(FRIEND, 1, 1200, -1, emptyList()), Entry(ME, 2, 1234, -1, listOf(11, 22)))) }
    }
    override fun upload(board: Long, method: Int, score: Int, details: List<Int>, done: (Uploaded?) -> Unit) {
        later { done(if (board == 99L && details == listOf(5, 6)) Uploaded(true, 1, 2) else null) }
    }
    override fun shares(done: (List<Share>?) -> Unit) {
        later { done(listOf(Share("SECOND", 1.25f), Share("FIRST", 50.5f), Share("TENTH", 0f))) }
    }
    override fun statsOf(user: Long, done: (Glance?) -> Unit) {
        later { done(null) }
    }

    override fun statsChanged() = clock.execute(post::changed)

    override fun person(user: Long, done: (Person?) -> Unit) {
        later { done(Person(user, "Stranger", "", 0, 1, 0)) }
    }
    override fun avatar(user: Long, size: Char, done: (Picture?) -> Unit) {
        later { done(Picture(4, 2, ByteArray(32) { it.toByte() })) }
    }
    override fun icon(name: String, done: (Picture?) -> Unit) {
        later { done(null) }
    }
    override fun presence(all: Map<String, String>) {
        shown = all
    }
    override fun missed(what: String) {
        missing += what
    }
}

/** Waits for one game to come and go, and then says whether it did here what it was to do. */
fun stand(folder: File) {
    val stand = Stand(folder)
    val desk = Desk(stand)
    stand.desk = desk
    File(folder, "address.new").apply { writeText(desk.address) }.renameTo(File(folder, "address"))
    fun within(seconds: Int, done: () -> Boolean) = (0 until seconds * 10).any { done() || run { Thread.sleep(100); false } }
    val wrong = ArrayList<String>()
    if (!within(100) { desk.busy }) wrong += "no game came"
    else if (!within(100) { !desk.busy }) wrong += "the game never ended"
    val sent = stand.letters.flatMap { it.stats.entries }.associate { it.key to it.value }
    if (sent != mapOf(1 to 8, 2 to 2.25f.toRawBits(), 3 to 3)) wrong += "Steam was sent $sent"
    if (stand.letters.flatMap { it.unlocked } != listOf("SECOND")) wrong += "Steam was told of ${stand.letters.flatMap { it.unlocked }}"
    if (stand.stats.unsent) wrong += "something was not sent"
    if (stand.shown != mapOf("status" to "Testing")) wrong += "the status is ${stand.shown}"
    if (stand.cancelled == 0) wrong += "no ticket was given back"
    if ("Networking::SendP2PPacket" !in stand.missing) wrong += "nothing was heard of the missing call"
    println("The game asked for what there is not: ${stand.missing.distinct()}")
    println(if (wrong.isEmpty()) "The app's side is right" else "wrong: " + wrong.joinToString("; "))
    exitProcess(if (wrong.isEmpty()) 0 else 1)
}

fun main(arguments: Array<String>) = if (arguments.firstOrNull() == "check") check(File(arguments[1])) else stand(File(arguments[0]))
