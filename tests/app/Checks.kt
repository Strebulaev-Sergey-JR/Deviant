import app.gamedeck.local.Installers
import app.gamedeck.local.OwnRules
import app.gamedeck.local.PieceHasher
import app.gamedeck.play.Control
import app.gamedeck.play.Dictation
import app.gamedeck.play.Own
import app.gamedeck.play.Own.STEAM
import app.gamedeck.play.Presses
import app.gamedeck.play.ReadyPads
import app.gamedeck.play.Scripts
import app.gamedeck.play.Suspects
import app.gamedeck.play.Unity
import app.gamedeck.steam.Requirements
import app.gamedeck.steam.Requirements.Line
import app.gamedeck.steam.Rich
import java.io.File
import java.nio.file.Files
import kotlin.math.abs
import kotlin.math.hypot
import kotlin.system.exitProcess

private var failed = 0

internal fun <T> same(what: String, found: T, wanted: T) {
    if (found == wanted) return
    failed++
    println("wrong: $what is $found, not $wanted")
}

/** Starts a game that cannot do with [bad] until nothing changes any more. Gives what was left out each time. */
private fun starts(bad: Set<Own>): Pair<List<Set<Own>>, Suspects> {
    var known = Suspects()
    val all = ArrayList<Set<Own>>()
    repeat(8) {
        all += known.without
        val took = Own.entries.toSet() - known.without
        if (known.suspected(took).isNotEmpty()) known = if (took.any { it in bad }) known.failed(took) else known.good(took)
    }
    return all to known
}

/** Recognisers that fail, one after another, as no phone at hand does on demand. */
private fun dictation() {
    val asked = Dictation(listOf("a/.One", "b/.Two"))
    same("the phone's own is asked first", asked.now, Dictation.Try(null, true))
    same("a language it lacks is left out", asked.failed(12, "xx") to asked.now, true to Dictation.Try(null, false))
    same("then the next is asked", asked.failed(5, "xx") to asked.now, true to Dictation.Try("a/.One", true))
    same("and the next", asked.failed(9, "xx") to asked.now, true to Dictation.Try("b/.Two", true))
    same("nobody is left", asked.failed(3, "xx") to asked.cause, false to Dictation.Cause.BUSY)
    same(
        "what the report says",
        asked.told("given up").let { listOf(it.size, it.first(), it.last()) },
        listOf(5, "the phone's recogniser, language xx: error 12", "ended: given up"),
    )
    val silent = Dictation(listOf("a/.One"))
    same("nothing heard ends it", silent.failed(7, "xx") to silent.cause, false to Dictation.Cause.HEARD_NOTHING)
}

private fun own() {
    same("own games' numbers", listOf(-2, -999_999_999, -1_000_000_000, OwnRules.PENDING).map(OwnRules::own), listOf(false, false, true, true))
    same("a name from a folder", OwnRules.name("Half_Life  GOTY"), "Half Life GOTY")
    same("a name from a split archive", OwnRules.name("Some.Game.part01.rar"), "Some Game")
    same("a version stays", OwnRules.name("Game v1.2.zip"), "Game v1.2")
    same("a name from a 7z in parts", OwnRules.name("game.7z.001"), "game")
    val programs = listOf("bin/tool.exe" to 90L, "hl_config.exe" to 80L, "HalfLife.exe" to 5L, "other.exe" to 50L)
    same(
        "the likeliest program first",
        OwnRules.rank("Half-Life", programs).map { it.first },
        listOf("HalfLife.exe", "other.exe", "bin/tool.exe", "hl_config.exe"),
    )
    same("the one folder around", OwnRules.top(listOf("Game/a.exe", "Game/data/b")), "Game/")
    same("files beside a folder", OwnRules.top(listOf("Game/a.exe", "readme.txt")), "")
    same("nothing there", OwnRules.top(emptyList()), "")
    val engine = (1..20).map { "engine/$it.dll" to 10L }
    fun game(name: String) = engine + (1..60).map { "www/$name$it.png" to it.toLong() }
    same("the same game again", OwnRules.alike(OwnRules.mark(game("a")), OwnRules.mark(game("a") + ("patch.dat" to 1L))), true)
    same("another game of the same engine", OwnRules.alike(OwnRules.mark(game("a")), OwnRules.mark(game("b"))), false)
    same("nothing known of one", OwnRules.alike(emptyList(), OwnRules.mark(game("a"))), true)
    val hasher = PieceHasher(4)
    hasher.add(ByteArray(3), 0, 3)
    hasher.add(ByteArray(7), 1, 6)
    same("pieces of a file", hasher.parts().map { it.offset to it.size }, listOf(0L to 4, 4L to 4, 8L to 1))
}

private fun installers() {
    same(
        "the installers among files, the likeliest first",
        Installers.candidates(listOf("redist/setup.exe" to 9L, "bin/setup.exe" to 9L, "setup.msi" to 1L, "game.exe" to 5L, "Setup_x.exe" to 2L))
            .map { it.first },
        listOf("Setup_x.exe", "setup.msi", "bin/setup.exe"),
    )
    same(
        "what an installer has made",
        Installers.made(
            setOf("Program Files", "windows", "users"),
            setOf("Program Files", "Program Files/Game", "Program Files/Game/bin", "Program Files/Common Files", "DirectX", "GOG Games", "GOG Games/Other"),
        ),
        listOf("GOG Games/Other", "Program Files/Game"),
    )
    same("a new folder at the root", Installers.made(emptySet(), setOf("Game", "Game/data")), listOf("Game"))
    same("the folders around a program", Installers.around("Program Files/Maker/Game/a.exe"), listOf("Program Files/Maker", "Program Files/Maker/Game"))
    same("a folder at the root", Installers.around("Game/a.exe"), listOf("Game"))
    same(
        "a user's own folders are no game's",
        listOf("users/steamuser/a.exe", "users/steamuser/Documents/a.exe", "users/steamuser/AppData/Roaming/a.exe").map(Installers::around),
        List(3) { emptyList<String>() },
    )
    same("a folder among a user's own", Installers.around("users/steamuser/Desktop/Game/a.exe"), listOf("users/steamuser/Desktop/Game"))
    same("a program with no folder of its own", listOf("a.exe", "Program Files/a.exe", "windows/a.exe").map(Installers::around), List(3) { emptyList<String>() })
    same("a name is not a part brought along", Installers.candidates(listOf("Monopoly/setup.exe" to 1L, "mono/setup.exe" to 1L)).map { it.first }, listOf("Monopoly/setup.exe"))
}

private fun requirements() {
    same(
        "what the store says of a computer",
        Requirements.lines(
            "<strong>Minimum:</strong><br><ul class=\"bb_ul\"><li>Requires a 64-bit system<br></li>" +
                "<li><strong>OS *:</strong> Windows 10<br></li><li><strong>Memory</strong>: 12&nbsp;GB<br></li></ul>",
        ),
        listOf(Line(null, "Requires a 64-bit system"), Line("OS", "Windows 10"), Line("Memory", "12 GB")),
    )
    same("a label apart from its words", Requirements.lines("<strong>Notes:</strong><br><strong>Sound:</strong><br>Any &amp; all"), listOf(Line("Sound", "Any & all")))
    same("nothing at all", Requirements.lines(""), emptyList<Line>())
}

private fun suspects() {
    val none = emptySet<Own>()
    val all = setOf(STEAM)
    same("a game that goes well", starts(none), List(8) { none } to Suspects(cleared = Own.entries.toSet()))
    val (without, known) = starts(all)
    same("what is left out", without, List(8) { if (it == 0) none else all })
    same("who stays out", known.without, all)
    same("nothing of ours", Suspects().failed(none), Suspects(cameToNothing = true))

    same("one short run", Suspects().short(all).without, none)
    same("two of them", Suspects().short(all).short(all), Suspects(out = all, cameToNothing = true))
    same("a longer one between them", Suspects().short(all).calm().short(all).without, none)
    same("the last run", listOf(Suspects().short(all), Suspects().short(all).calm(), Suspects().failed(all).good(none)).map { it.cameToNothing }, listOf(true, false, false))
}

/** A game as the engine lays it out: [files] beside its program, by their names, and what is in them. */
private fun unity(vararg files: Pair<String, String>, given: String = "", fast: Int = 4, quiet: Boolean = true): String {
    val folder = Files.createTempDirectory("unity").toFile()
    for ((name, text) in files) File(folder, name).apply { parentFile.mkdirs() }.writeText(text)
    return Unity.arguments(File(folder, "My Game.exe"), given, fast, quiet).also { folder.deleteRecursively() }
}

private fun arguments() {
    // As the engine writes it: some numbers, then the version and the system it is for.
    fun made(version: String) = "my game_data/globalgamemanagers" to "\u0000\u0000\u0000\u0016\u0000\u0000$version\u0000\u0013"
    val mono = "MonoBleedingEdge/x" to ""
    same("a game of another engine", unity("Data/globalgamemanagers" to "2021.3.5f1", given = "-x"), "-x")
    same("one that does not tell its version", unity(made("?"), mono), "")
    same("an old one", unity(made("5.6.7f1"), mono), "-nolog")
    same("before 2019.1", unity(made("2018.4.36f1"), mono), "-nolog")
    same("2019.2", unity(made("2019.2.1f1"), mono), "-nolog -gc-max-time-slice 3")
    same("2019.3", unity(made("2019.3.0f6"), mono), "-nolog -job-worker-count 3 -gc-max-time-slice 3")
    same("Unity 6", unity(made("6000.0.23f1"), mono), "-nolog -job-worker-count 3 -gc-max-time-slice 3")
    same("packed into one file", unity("My Game_Data/data.unity3d" to "UnityFS\u0000\u0000\u0000\u0000\u00085.x.x\u00002022.3.10f1\u0000", mono), "-nolog -job-worker-count 3 -gc-max-time-slice 3")
    same("made into the processor's language", unity(made("2021.3.5f1"), "GameAssembly.dll" to ""), "-nolog -job-worker-count 3")
    same("few fast cores", unity(made("2021.3.5f1"), fast = 2), "-nolog -job-worker-count 2")
    same("many of them", unity(made("2021.3.5f1"), fast = 8), "-nolog -job-worker-count 4")
    same("after a start that came to nothing", unity(made("2021.3.5f1"), quiet = false), "-job-worker-count 3")
    same("what the makers have settled", unity(made("2021.3.5f1"), mono, "my game_data/boot.config" to "wait-for-native-debugger=0\ngc-max-time-slice=5\n"), "-nolog -job-worker-count 3")
    same("what the player has written", unity(made("2021.3.5f1"), mono, given = "-screen-width 800 -Job-Worker-Count 1 -logFile x"), "-screen-width 800 -Job-Worker-Count 1 -logFile x -gc-max-time-slice 3")
}

/** How far two controls are from one another on a screen: all of them have round ends. */
private fun between(one: Control, other: Control, across: Float, along: Float): Float {
    fun middle(start: Float, size: Float) = start + size / 2
    val aside = abs(middle(one.left(across), one.width) - middle(other.left(across), other.width))
    val above = abs(middle(one.top(along), one.height) - middle(other.top(along), other.height))
    val straight = (one.width - one.height + other.width - other.height) / 2
    return hypot(maxOf(0f, aside - straight), above) - (one.height + other.height) / 2
}

private fun pads() {
    val away = ReadyPads.AWAY
    for ((name, layouts) in listOf("pad" to ReadyPads.PADS, "keys" to ReadyPads.KEYS)) for ((number, controls) in layouts.withIndex()) {
        for ((across, along) in listOf(ReadyPads.WIDTH to ReadyPads.HEIGHT, 640f to 360f, 800f to 360f, 914f to 411f, 1280f to 800f)) {
            val where = "$name $number on $across by $along"
            for ((i, one) in controls.withIndex()) {
                val nearest = minOf(one.left(across), across - one.left(across) - one.width, one.top(along), along - one.top(along) - one.height)
                same("$where: whether ${one.does} is far from the edges", nearest >= away, true)
                for (other in controls.drop(i + 1)) {
                    val gap = between(one, other, across, along)
                    same("$where: whether ${one.does} and ${other.does} are apart, by $gap", gap >= APART, true)
                }
            }
        }
        // A stick is pushed hard and past its ring: what is pressed for itself stands well clear of it.
        if (name == "pad") {
            val sticks = controls.filter { it.kind == Control.Kind.STICK }
            val others = controls.filter { it.kind == Control.Kind.CROSS || it.does == "L3" || it.does == "R3" }
            for (stick in sticks) for (other in others) {
                val gap = between(stick, other, ReadyPads.WIDTH, ReadyPads.HEIGHT)
                same("$name $number: whether ${other.does} is clear of ${stick.does}, by $gap", gap >= CLEAR, true)
            }
        }
        same("$name $number: something twice", controls.map { it.kind to it.does }.toSet().size, controls.size)
    }
}

private const val APART = 6f
private const val CLEAR = 24f

/** A file for Windows as far as the word that says for which processor it is. */
private fun library(machine: Int) = ByteArray(0x100).also {
    it[0x3C] = 0x80.toByte()
    it[0x80] = 'P'.code.toByte()
    it[0x81] = 'E'.code.toByte()
    it[0x84] = machine.toByte()
    it[0x85] = (machine shr 8).toByte()
}

/** What of a game with these files goes to the check, as paths in it, or null. */
private fun scripts(engine: Int, vararg files: String): List<String>? {
    val folder = Files.createTempDirectory("game").toFile()
    for (name in files) File(folder, name).apply { parentFile.mkdirs() }.writeBytes(library(engine))
    val found = Scripts.of(File(folder, "Game.exe"))
    return found?.let { game -> listOf(game.engine, game.code, game.player).map { it.relativeTo(folder).invariantSeparatorsPath } }
        .also { folder.deleteRecursively() }
}

private fun csharp() {
    val pc = 0x8664
    val engine = "MonoBleedingEdge/EmbedRuntime/mono-2.0-bdwgc.dll"
    val code = "Game_Data/Managed/Assembly-CSharp.dll"
    same("C# of a game", scripts(pc, "Game.exe", "UnityPlayer.dll", engine, code), listOf(engine, "Game_Data/Managed", "UnityPlayer.dll"))
    same("in other letters", scripts(pc, "Game.exe", "unityplayer.dll", engine.uppercase(), "game_data/managed/A.dll"), listOf(engine.uppercase(), "game_data/managed", "unityplayer.dll"))
    same("without a player of its own", scripts(pc, "Game.exe", engine, code), listOf(engine, "Game_Data/Managed", "Game.exe"))
    same("of 32 bits", scripts(0x14C, "Game.exe", "UnityPlayer.dll", engine, code), listOf(engine, "Game_Data/Managed", "UnityPlayer.dll"))
    same("made into the processor's language", scripts(pc, "Game.exe", "UnityPlayer.dll", "GameAssembly.dll", "Game_Data/globalgamemanagers"), null)
    same("not made with Unity", scripts(pc, "Game.exe", engine), null)
    for (older in listOf("Game_Data/Mono/mono.dll", "Game_Data/Mono/EmbedRuntime/mono.dll", "Mono/EmbedRuntime/mono.dll")) {
        same("an older engine at $older", scripts(0x14C, "Game.exe", older, code), listOf(older, "Game_Data/Managed", "Game.exe"))
    }
    same("both engines", scripts(pc, "Game.exe", "Game_Data/Mono/mono.dll", engine, code), listOf(engine, "Game_Data/Managed", "Game.exe"))

    fun foreign(engine: Int, vararg files: String): Boolean {
        val folder = Files.createTempDirectory("game").toFile()
        for (name in files) File(folder, name).apply { parentFile.mkdirs() }.writeBytes(library(engine))
        return Scripts.foreign(File(folder, "Game.exe")).also { folder.deleteRecursively() }
    }
    same("ours stands for it", foreign(pc, "Game.exe", engine, code), false)
    same("an engine of 32 bits", foreign(0x14C, "Game.exe", engine, code), false)
    same("an older engine", foreign(pc, "Game.exe", "Game_Data/Mono/mono.dll", code), false)
    same("another engine", foreign(pc, "Game.exe", "Game_Data/Mono/mono-1.0.dll", code), true)
    same(".NET of its own", foreign(pc, "Game.exe", "coreclr.dll"), true)
    same("no C# to run", foreign(pc, "Game.exe", "GameAssembly.dll", "Game_Data/globalgamemanagers"), false)

    fun told(ended: Int?, verdict: List<String>) = Scripts.told(ended, verdict, "try again")
    val done = "9488 methods, 9449 kept in 7403 KB, 1.4 seconds, 60 MB at most"
    same("a yes", told(0, listOf("yes", "not needed: A:B ()", done)), "yes\n  not needed: A:B ()\n  $done")
    val absent = List(60) { "absent: mono_$it" }
    same("a long no", told(1, listOf("no") + absent + done), (listOf("no") + absent.take(40) + "and 20 more" + done).joinToString("\n  "))
    same("a no before anything was compiled", told(1, listOf("no", "absent: mono_a")), "no\n  absent: mono_a")
    val much = "System.dll, as it took more than half of the free memory"
    same("too large", told(1, listOf("no", "not finished: $much", "note: a")), "try again\n  stopped at $much\n  note: a")
    val begun = listOf("no", "not finished: System.dll")
    same("too long", told(100, begun), "try again\n  it took too long\n  stopped at System.dll")
    same("stopped", told(null, begun), "try again\n  it did not come to an end\n  stopped at System.dll")
    same("broken off", told(139, begun), "try again\n  it broke off with 139\n  stopped at System.dll")
    same("the game's own engine", told(4, emptyList()), "no answer, the game's own engine was loaded")
}

private fun presses() {
    val presses = Presses(listOf("A", "B", "X"))
    same("nothing pressed", presses.news(), null)
    for (time in listOf(90L, 14L, 101L, 95L, 400L)) presses.add(0, time, time < 50)
    for (i in 1..7) presses.add(2, 2500, false)
    val told = listOf("X 7 times, middle hold over 1000 ms, shortest 2500, 0 from near an edge", "A 5 times, middle hold 92 ms, shortest 14, 1 from near an edge")
    same("what was pressed", presses.news(), told)
    same("nothing new", presses.news(), null)
    presses.add(1, 338, false)
    same("pressed once", presses.news()?.last(), "B 1 times, middle hold 338 ms, shortest 338, 0 from near an edge")
    presses.takenAway()
    same("fingers taken away", presses.news(), listOf("Android took the fingers away 1 times") + told + "B 1 times, middle hold 338 ms, shortest 338, 0 from near an edge")
}

/** What the app decides by itself and needs no phone for. */
/** A picture of a message is shown, and its address is not written beside it. */
private fun pictures() {
    val address = "https://images.steamusercontent.com/ugc/1/ABC/"
    for (message in listOf(
        address,
        "[img src=$address][/img]",
        "[img src=$address height=20 width=10]$address[/img]",
        "[img src=\"$address\"][url=$address]$address[/url][/img]",
        "[img src=$address][/img] $address",
        "[url=$address][img src=$address]$address[/img][/url]",
    )) {
        val shown = Rich.of(message)
        same("the picture of $message", shown.picture, address)
        same("the words of $message", shown.body, "")
    }
    same("words beside a picture", Rich.of("look [img src=$address]$address[/img]").body, "look")
}

fun main() {
    own()
    dictation()
    installers()
    every()
    suspects()
    requirements()
    arguments()
    csharp()
    pads()
    sticks()
    sizes()
    presses()
    pictures()
    installer()
    releases()
    logs()
    println(if (failed == 0) "all right" else "$failed wrong")
    exitProcess(if (failed == 0) 0 else 1)
}
