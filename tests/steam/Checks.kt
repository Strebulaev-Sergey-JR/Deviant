import app.gamedeck.light.Cloud
import app.gamedeck.light.Desk
import app.gamedeck.light.Licence
import app.gamedeck.light.Lobbies
import app.gamedeck.light.LobbyFilter
import app.gamedeck.light.LobbyInfo
import app.gamedeck.light.Record
import app.gamedeck.light.Records
import app.gamedeck.light.Needs
import app.gamedeck.light.Outcome
import app.gamedeck.light.Packed
import app.gamedeck.light.Save
import app.gamedeck.light.SavePlaces
import app.gamedeck.light.SaveRule
import app.gamedeck.light.SaveSync
import app.gamedeck.light.StatsBook
import app.gamedeck.light.StatsPost
import app.gamedeck.light.Step
import app.gamedeck.light.planSaves
import java.io.File
import java.io.IOException
import java.net.InetAddress
import java.net.Socket
import java.security.KeyPairGenerator
import java.security.Signature
import java.util.concurrent.Executors
import java.util.concurrent.TimeUnit
import kotlin.system.exitProcess

private var failed = 0

private fun <T> same(what: String, found: T, wanted: T) {
    if (found == wanted) return
    failed++
    println("wrong: $what is $found, not $wanted")
}

/** The parts of the app's side that need no phone. [folder] is empty and may be filled. */
fun check(folder: File) {
    stats(File(folder, "stats"))
    post(File(folder, "post"))
    licence()
    saves()
    places(File(folder, "places"))
    sync(File(folder, "sync"))
    copies(File(folder, "copies"))
    forgotten(File(folder, "forgotten"))
    needs(File(folder, "needs"))
    lobbies()
    desk(File(folder, "desk"))
    println(if (failed == 0) "all right" else "$failed wrong")
    exitProcess(if (failed == 0) 0 else 1)
}

private fun StatsBook.wins() = value(numbers.first { it.name == "wins" })
private fun StatsBook.has(name: String) = got(achievements.first { it.name == name })

private fun stats(file: File) {
    var book = StatsBook(file, GAME)
    same("known before Steam said anything", book.known, false)
    book.take(SCHEMA, 7, mapOf(1 to 3), mapOf(3 to emptyList()))
    same("the numbers", book.numbers.map { it.name }, listOf("wins", "distance"))
    same("the achievements", book.achievements.map { it.name }, listOf("FIRST", "SECOND", "TENTH"))
    same("a number that Steam has none of", Float.fromBits(book.value(book.numbers[1])), 0.5f)
    book.store(listOf("wins" to 5), listOf(Triple("FIRST", true, 99)))
    // The phone may go off at any time.
    book = StatsBook(file, GAME)
    same("wins after a new start", book.wins(), 5)
    same("the first after a new start", book.has("FIRST"), true)
    val letter = book.letter()!!
    same("what Steam is sent", letter.stats, mapOf(1 to 5, 3 to 1))
    same("the state it builds on", letter.checksum, 7)
    // The game goes on while that is under way.
    book.store(listOf("wins" to 6), listOf(Triple("SECOND", true, 100)))
    book.stored(letter, 8, emptyMap())
    same("what is left to send", book.letter()?.stats, mapOf(1 to 6, 3 to 3))
    same("which are new", book.letter()?.unlocked, listOf("SECOND"))
    // Another machine has been further, and has reached the first as well.
    book.take(ByteArray(0), 9, mapOf(1 to 8, 3 to 1), mapOf(3 to listOf(50)))
    same("the larger number", book.wins(), 8)
    same("what is left after that", book.letter()?.stats, mapOf(3 to 3))
    book.store(listOf("wins" to 10), emptyList())
    same("an achievement for ten wins", book.has("TENTH"), true)
    val all = book.letter()!!
    book.stored(all, 10, mapOf(1 to 8))
    same("a number that Steam refused", book.wins(), 8)
    same("whether anything is left", book.unsent, false)
    val other = book.glance(mapOf(1 to 4, 3 to 2), mapOf(3 to listOf(0, 60)))
    same("somebody else's numbers", other.numbers, listOf(Triple("wins", false, 4), Triple("distance", true, 0.5f.toRawBits())))
    same("somebody else's achievements", other.achievements, listOf("SECOND" to 60))
    book.reset(achievementsToo = true)
    same("wins after a reset", book.wins(), 0)
    same("achievements after a reset", book.achievements.any(book::got), false)
    same("Steam hears of it", book.letter()?.stats, mapOf(1 to 0, 3 to 0))
    book.store(listOf("unknown" to 1), listOf(Triple("NONE", true, 1)))
    same("nothing is made up", book.letter()?.stats, mapOf(1 to 0, 3 to 0))
}

private fun post(file: File) {
    val book = StatsBook(file, GAME)
    book.take(SCHEMA, 1, mapOf(1 to 0), emptyMap())
    val clock = Executors.newSingleThreadScheduledExecutor()
    val sent = ArrayList<StatsBook.Letter>()
    val said = ArrayList<Pair<Int, List<String>>>()
    var answer = StatsPost.Answer(Outcome.NO_CONNECTION)
    val post = StatsPost(
        book, clock,
        send = { letter, done ->
            sent += letter
            done(if (letter.checksum == 1 && answer.outcome == Outcome.OK) StatsPost.Answer(Outcome.INVALID, stale = true) else answer)
        },
        refresh = { done ->
            book.take(ByteArray(0), 2, mapOf(1 to 0), emptyMap())
            done(true)
        },
        stored = { outcome, unlocked -> said += outcome to unlocked },
    )
    fun act(what: () -> Unit) {
        clock.submit(what).get()
        repeat(5) { clock.submit {}.get() }
    }
    act { book.store(listOf("wins" to 1), emptyList()); post.changed() }
    same("sent without a net", sent.size, 1)
    same("said without a net", said, emptyList())
    same("kept without a net", book.unsent, true)
    answer = StatsPost.Answer(Outcome.OK, 3)
    act { post.flush() }
    same("sent again after Steam's state had changed", sent.map { it.checksum }, listOf(1, 1, 2))
    same("said once Steam has it", said, listOf(Outcome.OK to emptyList()))
    same("nothing left", book.unsent, false)
    act { book.store(listOf("wins" to 2), emptyList()); post.changed() }
    act { book.store(listOf("wins" to 3), emptyList()); post.changed() }
    same("numbers that follow at once wait", sent.size, 3)
    act { book.store(emptyList(), listOf(Triple("FIRST", true, 5))); post.changed() }
    Thread.sleep(1500)
    act {}
    same("an achievement does not", sent.size, 4)
    same("and takes the numbers along", sent.last().stats, mapOf(1 to 3, 3 to 1))
    same("which is said", said.last(), Outcome.OK to listOf("FIRST"))
    clock.shutdown()
    clock.awaitTermination(1, TimeUnit.SECONDS)
}

private fun licence() {
    val keys = KeyPairGenerator.getInstance("RSA").apply { initialize(1024) }.generateKeyPair()
    val body = Packed().int(4).long(ME).int(GAME).int(1).int(2).int(0).int(1000).int(2000)
        .short(1).int(77).short(2).int(12341).short(1).int(78).int(12342).short(0).short(0).done()
    val signed = Packed().int(body.size + 4).raw(body).done()
    val signature = Signature.getInstance("SHA1withRSA").run {
        initSign(keys.private)
        update(signed)
        sign()
    }
    val licence = Licence.read(signed + signature)
    same("the owner", licence?.user, ME)
    same("the game", licence?.app, GAME)
    same("until when", licence?.expires, 2000L)
    same("the additions", licence?.additions, setOf(12341, 12342))
    same("what it was bought in", licence?.packages, listOf(77))
    same("a true one", licence?.genuine(keys.public), true)
    val changed = signed.copyOf().also { it[16]++ }
    same("a forged one", Licence.read(changed + signature)?.genuine(keys.public), false)
    same("a short one", Licence.read(signed), null)
    same("an empty one", Licence.read(ByteArray(0)), null)
}

private fun saves() {
    fun save(sha: String, time: Long = 0) = Save(sha, 1, time)
    fun plan(here: Save?, there: Save?, before: String?) =
        planSaves(listOfNotNull(here?.let { "a" to it }).toMap(), listOfNotNull(there?.let { "a" to it }).toMap(), listOfNotNull(before?.let { "a" to it }).toMap())
            .joinToString { "${it.act}${if (it.keep) " keep" else ""}" }
    same("nothing new", plan(save("1"), save("1"), "1"), "")
    same("the same on both sides without a past", plan(save("1"), save("1"), null), "")
    same("new from another machine", plan(save("1"), save("2"), "1"), Step.Act.FETCH.name)
    same("first start here", plan(null, save("2"), null), Step.Act.FETCH.name)
    same("played here", plan(save("2"), save("1"), "1"), Step.Act.SEND.name)
    same("first save of all", plan(save("2"), null, null), Step.Act.SEND.name)
    same("deleted here", plan(null, save("1"), "1"), Step.Act.DROP_THERE.name)
    same("deleted elsewhere", plan(save("1"), null, "1"), Step.Act.DROP_HERE.name)
    same("deleted here, changed elsewhere", plan(null, save("2"), "1"), Step.Act.FETCH.name)
    same("changed here, deleted elsewhere", plan(save("2"), null, "1"), Step.Act.SEND.name)
    same("changed on both, newer there", plan(save("2", 10), save("3", 20), "1"), "FETCH keep")
    same("changed on both, newer here", plan(save("2", 30), save("3", 20), "1"), "SEND keep")
}

/** Steam's cloud, with whatever may go wrong on the way to it. */
private class FakeCloud : Cloud {
    class Kept(val data: ByteArray, val time: Long)

    val saves = LinkedHashMap<String, Kept>()
    var number = 1L
    var empty = false
    var damaged = false
    var breaksAfter = -1
    var ended = ""

    fun has(name: String, text: String, time: Long) {
        saves[name] = Kept(text.toByteArray(), time)
        number++
    }

    override fun list() = Cloud.Listing(number, if (empty) emptyList() else saves.map { (name, one) -> Cloud.Far(name, SaveSync.sha(one.data), one.data.size.toLong(), one.time) })
    override fun read(save: Cloud.Far) = if (damaged) ByteArray(3) else saves.getValue(save.name).data
    override fun change(up: List<String>, gone: List<String>, work: () -> Unit): Long {
        ended = "broken off"
        work()
        ended = "sent $up, dropped $gone"
        return ++number
    }
    override fun put(name: String, data: ByteArray, sha: String, time: Long) {
        if (breaksAfter-- == 0) throw IOException("No connection")
        saves[name] = Kept(data, time)
    }
    override fun drop(name: String) {
        saves.remove(name)
    }
}

private fun sync(folder: File) {
    val own = File(folder, "own").apply { mkdirs() }
    val kept = File(folder, "kept")
    val places = SavePlaces(File(folder, "windows"), File(folder, "game"), own, emptyList(), ME)
    fun fresh(room: Long = 1000) = SaveSync(places, room, 5, File(folder, "notes"), kept)
    fun here() = own.walkTopDown().filter { it.isFile }.associate { it.relativeTo(own).invariantSeparatorsPath to it.readText() }.toSortedMap().toMap()
    fun there(cloud: FakeCloud) = cloud.saves.mapValues { String(it.value.data) }.toSortedMap().toMap()
    fun keptNow() = kept.walkTopDown().filter { it.isFile }.map { it.readText() }.toSet()
    fun play(name: String, text: String, time: Long) = File(own, name).run {
        parentFile.mkdirs()
        writeText(text)
        setLastModified(time * 1000)
    }
    fun fails(cloud: FakeCloud, room: Long = 1000, free: () -> Boolean = { true }) = try {
        fresh(room).sync(cloud, free)
        "went through"
    } catch (e: IOException) {
        e.message
    }

    val cloud = FakeCloud()
    cloud.has("slot/one.sav", "a", 1000)
    cloud.has("two.sav", "b", 1000)
    same("while the game has them", fails(cloud) { false }, "The game has the saves")
    same("nothing is written then", here(), emptyMap<String, String>())
    fresh().sync(cloud) { true }
    same("fetched", here(), mapOf("slot/one.sav" to "a", "two.sav" to "b"))
    same("with their time", File(own, "two.sav").lastModified(), 1000_000L)
    same("nothing left to send", fresh().unsent(), emptyList<String>())

    play("two.sav", "b2", 2000)
    play("three.sav", "c", 2000)
    File(own, "slot/one.sav").delete()
    same("what is left to send", fresh().unsent().toSet(), setOf("two.sav", "three.sav"))
    cloud.breaksAfter = 1
    same("broken off in the middle", fails(cloud), "No connection")
    same("which Steam hears", cloud.ended, "broken off")
    cloud.breaksAfter = -1
    fresh().sync(cloud) { true }
    same("sent", there(cloud), mapOf("three.sav" to "c", "two.sav" to "b2"))
    same("only what was left", cloud.ended, "sent [two.sav], dropped [slot/one.sav]")
    same("nothing changed here", here(), mapOf("three.sav" to "c", "two.sav" to "b2"))
    same("what the game deleted has a copy", "a" in keptNow(), true)

    own.deleteRecursively()
    own.mkdirs()
    fresh().begin()
    fresh().sync(cloud) { true }
    same("lost with a folder, not deleted by the game", here(), mapOf("three.sav" to "c", "two.sav" to "b2"))
    same("and still there", there(cloud), mapOf("three.sav" to "c", "two.sav" to "b2"))
    play("two.sav", "b2 and more", 2500)
    fresh().begin()
    same("what was played before a start is still to be sent", fresh().unsent(), listOf("two.sav"))
    play("two.sav", "b2", 2000)

    cloud.empty = true
    same("a cloud that seems empty", fails(cloud), "Steam's list of saves is not whole")
    cloud.empty = false
    cloud.has("two.sav", "b3", 3000)
    cloud.damaged = true
    same("a damaged save", fails(cloud), "The save came damaged")
    same("nothing lost by either", here(), mapOf("three.sav" to "c", "two.sav" to "b2"))
    cloud.damaged = false
    fresh().sync(cloud) { true }
    same("from another machine", here(), mapOf("three.sav" to "c", "two.sav" to "b3"))

    val notes = File(folder, "notes")
    cloud.has("two.sav", "theirs", 4000)
    play("two.sav", "mine", 5000)
    same("changed on both: nothing moves", fresh().sync(cloud) { true }, false)
    same("not even without an answer", fresh().sync(cloud) { true }, false)
    same("both stay as they are", here()["two.sav"] to there(cloud)["two.sav"], "mine" to "theirs")
    same("the question says when", SaveSync.clash(notes)?.let { it.mineTime to it.theirTime }, 5000L to 4000L)
    SaveSync.choose(notes, kept, mine = true)
    fresh().sync(cloud) { true }
    same("the phone's were chosen", there(cloud)["two.sav"], "mine")
    same("the other is kept", "theirs" in keptNow(), true)
    same("nothing left to ask", SaveSync.clash(notes), null)
    fresh().putBack()
    same("and can be brought back", here()["two.sav"], "theirs")
    fresh().sync(cloud) { true }
    same("to the cloud as well", there(cloud)["two.sav"], "theirs")
    cloud.has("two.sav", "theirs again", 7000)
    play("two.sav", "mine again", 6000)
    fresh().sync(cloud) { true }
    SaveSync.choose(notes, kept, mine = false)
    play("two.sav", "mine later", 7500)
    same("an answer is not for what came after it", fresh().sync(cloud) { true }, false)
    SaveSync.choose(notes, kept, mine = false)
    fresh().sync(cloud) { true }
    same("the cloud's were chosen", here()["two.sav"], "theirs again")
    same("this one is kept too", "mine later" in keptNow(), true)

    play("big.sav", "x".repeat(50), 8000)
    same("more than there is room for", fails(cloud, room = 40), "The saves do not fit in Steam's cloud")
    same("nothing is sent then", "big.sav" in cloud.saves, false)
    cloud.saves.remove("three.sav")
    cloud.number++
    fresh().sync(cloud) { true }
    same("deleted on another machine", "three.sav" in here(), false)
    same("but not without a copy", "c" in keptNow(), true)
    File(folder, "notes").delete()
    cloud.has("two.sav", "somewhere else", 9000)
    same("without a memory it is asked too", fresh().sync(cloud) { true }, false)
    SaveSync.choose(notes, kept, mine = false)
    fresh().sync(cloud) { true }
    same("and the answer done", here()["two.sav"], "somewhere else")
    same("and the other is kept", "theirs again" in keptNow(), true)
}

private fun copies(folder: File) {
    val own = File(folder, "own").apply { mkdirs() }
    val kept = File(folder, "kept")
    val places = SavePlaces(File(folder, "windows"), File(folder, "game"), own, emptyList(), ME)
    fun fresh() = SaveSync(places, 10_000, 100, File(folder, "notes"), kept)
    val names = (1..20).map { "$it.sav" }
    val cloud = FakeCloud()
    for (name in names) cloud.has(name, name, 1000)
    fresh().sync(cloud) { true }
    for (name in names) File(own, name).delete()
    fresh().sync(cloud) { true }
    same("all that the game deleted is gone there", cloud.saves.keys, emptySet<String>())
    val sets = kept.listFiles().orEmpty()
    same("in one set", sets.size, 1)
    same("with every one of them", sets.flatMap { it.list().orEmpty().toList() }.toSet(), names.toSet())
    File(own, names[0]).writeText("made anew")
    same("there is something to bring back", fresh().removed() != null, true)
    fresh().restore()
    same("all that is missing comes back", own.list().orEmpty().toSet(), names.toSet())
    same("and what is there stays", File(own, names[0]).readText(), "made anew")
    same("nothing more to bring back", fresh().removed(), null)
    fresh().sync(cloud) { true }
    same("back in the cloud as well", cloud.saves.keys, names.toSet())
    for (name in names) File(own, name).delete()
    fresh().sync(cloud) { true }
    kept.listFiles().orEmpty().sortedBy { it.name }.dropLast(1).forEach { it.deleteRecursively() }

    cloud.has("last.sav", "last", 2000)
    fresh().sync(cloud) { true }
    File(own, "last.sav").delete()
    File(own, "new.sav").writeText("new")
    repeat(2) {
        cloud.breaksAfter = 0
        runCatching { fresh().sync(cloud) { true } }
    }
    cloud.breaksAfter = -1
    fresh().sync(cloud) { true }
    same("tries that broke off leave no sets of their own", kept.listFiles().orEmpty().size, 2)
}

private fun forgotten(folder: File) {
    val own = File(folder, "own").apply { mkdirs() }
    val game = File(folder, "game").apply { mkdirs() }
    val notes = File(folder, "notes")
    val rules = listOf(SaveRule("gameinstall", "", "*.dat", false))
    val places = SavePlaces(File(folder, "windows"), game, own, rules, ME)
    fun fresh(most: Int = 100) = SaveSync(places, 10_000, most, notes, File(folder, "kept"))
    val cloud = FakeCloud()
    cloud.has("%gameinstall%slot.dat", "a", 1000)
    same("nothing was sent yet", SaveSync.lastSent(notes), 0L)
    fresh().sync(cloud) { true }
    same("fetched into the game's folder", File(game, "slot.dat").readText(), "a")

    // As when the game is deleted from the phone.
    File(game, "slot.dat").delete()
    SaveSync.forget(notes, "%gameinstall%")
    fresh().sync(cloud) { true }
    same("what went with the folder comes back", File(game, "slot.dat").readText(), "a")
    same("and stays in the cloud", cloud.saves.keys, setOf("%gameinstall%slot.dat"))

    File(own, "new.sav").writeText("b")
    val outcome = runCatching { fresh(most = 1).sync(cloud) { true } }
    same("more saves than Steam takes", outcome.exceptionOrNull()?.message, "The saves do not fit in Steam's cloud")
    fresh().sync(cloud) { true }
    same("when it was sent is noted", SaveSync.lastSent(notes) > 0, true)
}

private fun places(folder: File) {
    val windows = File(folder, "drive_c")
    val own = File(folder, "own")
    val low = File(windows, "users/steamuser/AppData/LocalLow/Studio/Game/12345678")
    low.mkdirs()
    File(low, "user1.dat").writeText("1")
    File(low, "user1.txt").writeText("1")
    File(low, "deep").mkdirs()
    File(low, "deep/user2.dat").writeText("2")
    File(own, "Slot").mkdirs()
    File(own, "Slot/One.sav").writeText("3")
    File(own, "Slot/two.sav.gamedeck-new").writeText("half")
    val rule = SaveRule("WinAppDataLocalLow", "Studio/Game/{Steam3AccountID}", "*.dat", false)
    same("a rule comes back", SaveRule.read(rule.line())?.line(), rule.line())
    val places = SavePlaces(windows, File(folder, "game"), own, listOf(rule), ME)
    same("the saves", places.all().keys, setOf("Slot/One.sav", "%WinAppDataLocalLow%Studio/Game/12345678/user1.dat"))
    val deep = SavePlaces(windows, File(folder, "game"), own, listOf(SaveRule(rule.root, rule.path, rule.pattern, true)), ME)
    same("with what lies deeper", deep.all().size, 3)
    same("a file by Steam's name", places.file("%WINAPPDATALOCALLOW%studio/game/12345678/USER1.dat"), File(low, "user1.dat"))
    same("a file by the game's name", places.file("slot/one.sav"), File(own, "Slot/One.sav"))
    same("a name that leads out", places.file("../x"), null)
    same("another that leads out", places.file("%GameInstall%a/../../x"), null)
    same("a folder that is not there", places.file("%MacHome%x"), null)
    same("names are the same however written", places.key("%WinAppDataLocalLow%Studio\\Game/{64BitSteamID}/A"), places.key("%winappdatalocallow%studio/game/$ME/a"))
}

private fun needs(folder: File) {
    folder.mkdirs()
    val known = setOf("SteamUser021", "SteamClient020", "STEAMAPPS_INTERFACE_VERSION008", "STEAMTIMELINE_INTERFACE_V004")
    val filler = ByteArray((1 shl 20) - 8)
    File(folder, "steam_api64.dll").writeBytes(filler + "SteamUser021\u0000SteamUser099\u0000NotSteamUser098\u0000SteamFriends017\u0000STEAMAPPS_INTERFACE_VERSION010\u0000".toByteArray())
    File(folder, "Game.exe").writeBytes("xx\u0000\u0000SteamClient040".toByteArray(Charsets.UTF_16LE) + ByteArray(4))
    File(folder, "other.dll").writeText("SteamUser100")
    same("the unknown versions", Needs.unknown(folder, known), setOf("SteamUser099", "STEAMAPPS_INTERFACE_VERSION010", "SteamClient040"))
    same("a quiet call", Needs.quiet("Screenshots::HookScreenshots"), true)
    same("one that matters", Needs.quiet("Networking::SendP2PPacket"), false)
    same("an unknown version matters", Needs.quiet("version SteamUser099"), false)
    same("a game for one", Needs.withOthers(listOf(2, 22, 28)), false)
    same("a game on one screen", Needs.withOthers(listOf(1, 2, 24, 37)), false)
    same("a game over the net", Needs.withOthers(listOf(1, 2, 24, 36)), true)
    same("a game with others somehow", Needs.withOthers(listOf(1)), true)
}

private fun lobbies() {
    val waiting = ArrayList<() -> Unit>()
    fun answered() = generateSequence { waiting.removeFirstOrNull() }.forEach { it() }
    val steam = FakeLobbies(ME) { waiting += it }
    val heard = ArrayList<Int>()
    val answers = ArrayList<Pair<Int, Boolean>>()
    val missed = ArrayList<String>()
    val all = Lobbies(steam, { ME }, { _, fill -> Packed().fill() }, { heard += it.id }, { missed += it })
    fun told() = heard.toList().also { heard.clear() }
    val answer = { record: Record, failed: Boolean -> answers += record.id to failed; Unit }
    val mine = FakeLobbies.MINE
    val theirs = FakeLobbies.THEIRS

    same("the size of what a game is told of lobbies", listOf(
        Records.lobbyEntered(1, 1), Records.lobbyData(1, 1, true), Records.lobbyMembers(1, 1, 1), Records.lobbySaid(1, 1, 0),
        Records.lobbyList(1), Records.lobbyKicked(1, true), Records.lobbyCreated(1, 1),
    ).map { it.data.size }, listOf(24, 24, 32, 24, 4, 24, 16))

    same("data of no lobby", all.data(mine, "a", "1"), false)
    all.create(2, 4, answer)
    same("nothing before Steam has answered", told(), emptyList())
    answered()
    same("what is heard of a new lobby", told(), listOf(513, 504, 505))
    same("how its call ends", answers.removeLast(), 513 to false)
    same("an empty name", all.data(mine, "", "1"), false)
    same("data of one's own", all.data(mine, "Name", "Mine"), true)
    same("the same again under the other case", all.data(mine, "name", "Mine"), true)
    same("Steam hears of it once", steam.asked.count { it.startsWith("change") }, 1)
    answered()
    same("said once Steam has it", told(), listOf(505))

    all.joinable(mine, false)
    same("a shut lobby has no place left", steam.asked.last(), "change 2 1 {Name=Mine}")
    answered()
    all.joinable(mine, true)
    same("and an open one its own limit", steam.asked.last(), "change 2 4 {Name=Mine}")
    answered()
    told()

    // What Steam still has of before a change of ours is not to undo it.
    all.data(mine, "map", "two")
    all.lobby(LobbyInfo(mine, 2, 0, ME, 4, 1, mapOf("Name" to "Mine"), null))
    all.type(mine, 0)
    same("both are kept", steam.asked.last(), "change 0 4 {Name=Mine, map=two}")
    answered()
    told()

    same("alone with a socket", run { all.listening(true); missed.size }, 0)
    all.joined(mine, FRIEND, "Gabe")
    same("somebody comes", told(), listOf(506))
    same("and no transport can bring them", missed, listOf("NetworkingSockets::ConnectionFromLobby"))
    all.listening(false)
    all.joinable(mine, false)
    same("shut with two in it", steam.asked.last(), "change 0 2 {Name=Mine, map=two}")
    all.owner(mine, FRIEND)
    same("is opened before it is given away", steam.asked.takeLast(2), listOf("change 0 4 {Name=Mine, map=two}", "own $FRIEND"))
    waiting.removeLast()
    answered()
    told()
    all.left(mine, FRIEND)
    same("and goes", told(), listOf(506))
    same("not twice", run { all.left(mine, FRIEND); told() }, emptyList())

    same("words are sent", all.say(mine, "hi".toByteArray()), true)
    answered()
    same("and come back", told(), listOf(507))

    same("somebody else's lobby to own", all.owner(mine, FRIEND), false)
    all.lost()
    same("without a connection there is none", told(), listOf(512))
    same("nor anything to leave", all.leave(mine), false)

    all.search(listOf(LobbyFilter(0, "name", 0, "Theirs", 0)), 10, answer)
    answered()
    same("what a search says", told(), listOf(510))
    same("what it asked", steam.filters.single().words to steam.asked.last(), "Theirs" to "list 10")
    all.join(theirs, answer)
    answered()
    same("what is heard on joining", told(), listOf(504, 505))
    same("data of somebody else's", all.data(theirs, "name", "x"), false)
    same("one's own as a member", all.memberData(theirs, "ready", "1"), true)
    answered()
    told()
    all.join(7, answer)
    answered()
    same("a lobby that is not there", told(), listOf(504))

    steam.online = false
    all.search(emptyList(), -1, answer)
    answered()
    same("a search without Steam fails", answers.removeLast() to told(), (510 to true) to emptyList<Int>())
    all.create(2, 4, answer)
    all.clear()
    same("the game's end leaves", steam.asked.last(), "leave $theirs")
    answers.clear()
    answered()
    same("what comes after it is for nobody", answers to told(), emptyList<Pair<Int, Boolean>>() to emptyList<Int>())
}

private fun desk(folder: File) {
    val stand = Stand(folder)
    Desk(stand).use { desk ->
        stand.desk = desk
        val (port, secret) = desk.address.split(':')
        fun answer(word: String): Int = Socket(InetAddress.getByAddress(byteArrayOf(127, 0, 0, 1)), port.toInt()).use { socket ->
            val hello = Packed().byte(1).int(1).text(word).int(GAME).int(1).done()
            socket.getOutputStream().write(Packed().blob(hello).done())
            socket.soTimeout = 5000
            socket.getInputStream().read()
        }
        same("who does not know the secret hears nothing", answer("wrong"), -1)
        same("who does is answered", answer(secret) >= 0, true)
    }
}
