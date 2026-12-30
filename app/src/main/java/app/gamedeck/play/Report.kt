package app.gamedeck.play

import android.app.Activity
import android.app.ActivityManager
import android.app.ApplicationExitInfo
import android.app.GameManager
import android.content.ClipData
import android.content.ClipboardManager
import android.content.Context
import android.os.Build
import android.os.SystemClock
import app.gamedeck.Games
import app.gamedeck.R
import app.gamedeck.Phone
import app.gamedeck.Savings
import app.gamedeck.SessionStore
import app.gamedeck.SteamException
import app.gamedeck.steam.ChatWatch
import app.gamedeck.stores.Secrets
import app.gamedeck.stores.Store
import app.gamedeck.stores.StoreAccounts
import app.gamedeck.stores.StoreIds
import java.io.File
import java.io.IOException
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale

/** What a player sends when something does not work: enough to tell why without seeing the phone. */
object Report {
    // Short, with what tells most first, and a limit well above what it comes to, so that nothing is cut off.
    private const val ERROR_LINES = 4
    private const val CRASH_LINES = 36
    private const val OWN_LINES = 6
    /** Of lines that differ only in their numbers these many of the last are told. */
    private const val ALIKE = 1
    private const val LOG_LINES = 6
    private const val LOGCAT_LINES = 4
    private const val STEAM_LINES = 4
    private const val SCRIPT_LINES = 48
    private const val SCRIPTS = "gamedeck: C#: "
    private const val FILES = 15
    private const val ENGINE_LINES = 40
    private const val DRIVER_LINES = 3
    private const val PART_LINES = 8
    /** The relay takes more than this, see server/report/worker.js. */
    private const val LIMIT = 40_000
    private const val SAMPLES = 12
    private const val EXITS = 2
    private const val PROGRAMS = 4
    private const val PACE_LINES = 2
    private const val PRESS_LINES = 2
    private const val MEMORY_LINES = 1
    /** Of what the phone said of itself: the last of a run, and more where it went off in one. */
    private const val PHONE_LINES = 3
    private const val CUT_LINES = 10
    private const val EARLIER_LINES = 24
    private val SIGN_INS = Regex("eyJ[A-Za-z0-9_-]+\\.[A-Za-z0-9_.-]+")
    private val STEAM_IDS = Regex("\\b7656119\\d{10}\\b|U:1:\\d+")
    private val TELLING = Regex("MESA|TU:|kgsl|[Vv]ulkan|Fatal signal|libc +:|GameDeck|Deviant")
    private val DRIVERS = Regex("TU_AUTOTUNE: Algorithm|^gamedeck: video/.* is decoded by ")
    /** A line of our parts that tells how much memory something takes. Those of C# have a section of their own. */
    private val SIZED = Regex("^gamedeck: (?!C#: |graphics chip: ).*\\d ?[KM]B\\b")
    private val NUMBERS = Regex("\\d+")
    /** Steam keeps a folder for each account, named by its number. */
    private val USER_FOLDERS = Regex("(userdata[\\\\/]+)\\d+", RegexOption.IGNORE_CASE)
    /** Programs that are there with every game. */
    private val SYSTEM = setOf(
        "explorer.exe", "services.exe", "winedevice.exe", "plugplay.exe", "svchost.exe", "rpcss.exe",
        "conhost.exe", "steam.exe", "steamservice.exe", "steamwebhelper.exe", "gamedeck-wait.exe",
    )
    /** What our parts say of themselves that has not yet helped anybody to find a fault. */
    private val DULL = Regex("put to rest|textures are kept|order of memory|pipelines were asked")
    private val ERRORS = Regex(":err:|^err: |^wine: |Unhandled|Assertion")

    /** Lines that every start has by the hundred. */
    private val NOISE = listOf(
        "init_physical_device", "vulkan_init_once", "vkGetInstanceProcAddr", "vkGetDeviceProcAddr",
        "lsteamclient disabled", "winebth", "tabtip", "kerberos", "com_get_class_object", "create_server class",
        "create_placeholder_file", "overriding CPU configuration",
    )

    /** Set where the library's process is ended while the service for messages runs in it. */
    var messagesClosed = false

    /** Noted when the game's desktop starts, for a report made later or from the library. */
    fun started(context: Context, appId: Int, command: List<String>, settings: GameSettings, parts: Parts.Choice, engine: String?) {
        val without = if (parts.without.isEmpty()) "" else "\nDoes not get on with our ${parts.without.joinToString()}"
        val scripts = if (engine == null) "" else "\nC#: ${engine.take(2000)}"
        // What the player typed stays with the player.
        // Of the settings only those are told that are not as they come.
        val usual = fields(GameSettings()).toSet()
        val chosen = fields(settings.copy(program = null, arguments = "")).filterNot(usual::contains)
            .joinToString().ifEmpty { "as they come" }
        file(context).writeLasting("$appId\n${command.joinToString(" ")}$without$scripts\nSettings: $chosen\n${if (Pace.detailed(context)) "Detailed data was collected\n" else ""}${free(context)} MB of memory were free before it")
        Flight.started(context)
        samples(context).delete()
        presses(context).delete()
        // What the last run's Direct3D said of itself is not this run's.
        File(Savings.textures(context, appId), "state").delete()
        Course.started(context)
        ChipLost.file(context).delete()
        Pace.started(context)
    }

    private fun fields(settings: GameSettings) = settings.toString().substringAfter('(').removeSuffix(")").split(", ")

    /** Notes how the buttons on the screen were pressed in this run, see [Presses]. */
    fun pressed(context: Context, lines: List<String>) = presses(context).writeLasting(lines.joinToString("\n") { "  $it" })

    private fun presses(context: Context) = File(context.filesDir, "presses")

    private fun samples(context: Context) = File(context.filesDir, "memory")

    private fun free(context: Context) = ActivityManager.MemoryInfo().also {
        context.getSystemService(ActivityManager::class.java).getMemoryInfo(it)
    }.availMem shr 20

    /** Kilobytes that a file of the kernel about a process counts under [name]. */
    private fun count(text: String, name: String) = text.lineSequence().firstOrNull { it.startsWith("$name:") }
        ?.filter(Char::isDigit)?.toLongOrNull() ?: 0L

    /**
     * Notes what memory is free and what the Windows programs hold. When Android ends a game for
     * want of memory, nothing else says so, and it can only be seen beforehand.
     */
    fun sample(context: Context, seconds: Long, running: List<WineProgram>) {
        val memory = ActivityManager.MemoryInfo()
        context.getSystemService(ActivityManager::class.java).getMemoryInfo(memory)
        var disk = 0L
        // Name, what it holds in memory and what of it is compressed: the second may be many times the first.
        val programs = running.map { program ->
            val status = read(File("/proc/${program.pid}/status"))
            disk += Savings.of(context, program.pid)["disk"] ?: 0L
            Triple(program.name, count(status, "VmRSS"), count(status, "VmSwap"))
        }
        val held = programs.sumOf { it.second }
        val compressed = programs.sumOf { it.third }
        val largest = programs.sortedByDescending { it.second + it.third }.take(4)
            .joinToString { "${it.first} ${it.second shr 10}+${it.third shr 10}" }
        val line = "  ${seconds}s: ${memory.availMem shr 20} MB free of ${memory.totalMem shr 20}, " +
            "Windows programs hold ${held shr 10} MB ($largest, held+compressed), " +
            "${compressed shr 10} compressed, ${disk shr 10} on the disk" +
            if (ChatWatch.running(context)) {
                // Android brings it back after the library's process was ended with it.
                ", messages service running" + if (messagesClosed) " again" else ""
            } else {
                if (messagesClosed) ", messages service closed with the library" else ""
            }
        val file = samples(context)
        val before = file.written().lines().filter { it.isNotBlank() }
        file.writeNowAndThen((before + line).takeLast(SAMPLES).joinToString("\n"))
    }

    /**
     * Keeps the gist of a run that ended badly, to be called before another game starts and writes
     * over it: a report made after that one still tells of it.
     */
    fun keepBad(context: Context) {
        val command = file(context)
        if (!command.isFile) return
        val log = File(context.filesDir, "wine/wine.log")
        val errors = try {
            if (log.isFile) tail(log, ERROR_LINES, 160, ALIKE) { ERRORS.containsMatchIn(it) && wanted(it) } else emptyList()
        } catch (e: IOException) {
            emptyList()
        }
        val began = SimpleDateFormat("MM-dd HH:mm:ss", Locale.US).format(Date(command.lastModified()))
        val lines = listOf("  begun $began: ${command.written().substringAfter('\n').replace('\n', ' ').take(400)}") +
            Flight.told(context, PHONE_LINES, CUT_LINES) + ChipLost.lines(context) + errors + Pace.told(context, PACE_LINES) +
            Course.lines(context).takeLast(PHONE_LINES * 2) + samples(context).written().lines().takeLast(MEMORY_LINES)
        // Its first line says which run it was, so that it is not told twice.
        val all = lines.joinToString("\n").lines().filter { it.isNotBlank() }
        // The newest lines tell what became of the run, so it is the middle that goes.
        val some = if (all.size <= EARLIER_LINES) all else all.take(EARLIER_LINES / 3) + all.takeLast(EARLIER_LINES - EARLIER_LINES / 3)
        earlier(context).writeLasting((listOf("${command.lastModified()}") + some).joinToString("\n") { it.take(1200) })
    }

    private fun earlier(context: Context) = File(context.filesDir, "previous-run")

    /** Why Android says this app's game processes ended, newest first. */
    private fun exits(context: Context): List<String> {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.R) return emptyList()
        // Android keeps these for long: an old one is easily taken for this run's.
        val began = file(context).lastModified()
        return context.getSystemService(ActivityManager::class.java)
            .getHistoricalProcessExitReasons(null, 0, 16)
            .filter { it.processName.endsWith(":game") }
            .take(EXITS)
            .map { exit ->
                val time = SimpleDateFormat("MM-dd HH:mm:ss", Locale.US).format(Date(exit.timestamp))
                val before = if (exit.timestamp < began) ", before this run" else ""
                val low = if (exit.reason == ApplicationExitInfo.REASON_LOW_MEMORY) " (out of memory)" else ""
                "  $time$before, reason ${exit.reason}$low, status ${exit.status}, ${exit.rss shr 10} MB, ${exit.description.orEmpty()}"
            }
    }

    /** What Android notes of why the phone last started, "" where it does not tell an app. */
    private fun restarted(): String {
        val why = listOf("sys.boot.reason.last", "sys.boot.reason", "ro.boot.bootreason").mapNotNull { name ->
            try {
                Runtime.getRuntime().exec(arrayOf("getprop", name)).inputStream.bufferedReader().use { it.readText().trim() }
                    .takeIf { it.isNotEmpty() }?.let { "$name $it" }
            } catch (e: IOException) {
                null
            }
        }
        return if (why.isEmpty()) "" else ", started as: ${why.joinToString()}"
    }

    /** Asks for the player's own words and sends them with the report. */
    fun send(activity: Activity, title: String, note: String = "") = ReportDialog.show(activity, title, note)

    fun copy(context: Context, title: String, note: String = "") {
        context.getSystemService(ClipboardManager::class.java)
            .setPrimaryClip(ClipData.newPlainText(title, text(context, title, note)))
    }

    /** Not for the main thread where it can be helped: logs are read whole. */
    fun text(context: Context, title: String, note: String) = buildString {
        appendLine(title)
        val version = context.packageManager.getPackageInfo(context.packageName, 0).versionName
        appendLine("Deviant $version, ${Phone.name}, ${Phone.chip}, Android API ${Build.VERSION.SDK_INT}${gameMode(context)}")
        appendLine("Storage: ${context.filesDir.usableSpace shr 20} MB free")
        // A phone that went off in a game says here that it did, and often why.
        appendLine("Phone on for ${SystemClock.elapsedRealtime() / 60_000} min${restarted()}")
        val number = file(context).takeIf { it.isFile }?.useLines { it.firstOrNull() }?.toIntOrNull() ?: 0
        // Which store the game that ran last is from.
        if (number != 0) appendLine("Store: ${StoreIds.store(number).fullName(context)}")
        if (note.isNotEmpty()) appendLine(note)
        val started = file(context).takeIf { it.isFile }?.readText().orEmpty()
        appendLine("Started: ${started.substringAfter('\n')}")
        val log = File(context.filesDir, "wine/wine.log").takeIf { it.isFile }
        fun section(name: String, lines: List<String>) {
            if (lines.isEmpty()) return
            appendLine("$name:")
            lines.forEach(::appendLine)
        }
        // The settings tell what was asked for, this what came of it: Wine's server says when it starts it.
        log?.let { file -> appendLine("Fast sync: ${if (file.useLines { all -> all.any { "fsync: up and running" in it } }) "running" else "off"}") }
        section("Steam turned down", SteamException.turnedDown())
        // Why it ended and what went wrong come first: the end of a long report may not arrive.
        section("Ended", exits(context))
        section("Graphics chip lost", ChipLost.lines(context))
        section("Phone during the run", Flight.told(context, PHONE_LINES, CUT_LINES))
        section("Crash", log?.let(::crash).orEmpty())
        section("Errors", log?.let { file -> tail(file, ERROR_LINES, 160, ALIKE) { ERRORS.containsMatchIn(it) && wanted(it) } }.orEmpty())
        // Whether the chip runs as fast as it can comes before the figures, which mean little without it.
        section("Speed", Pace.told(context, PACE_LINES))
        section("Start", Measured.launch(context))
        section("Whole run", Measured.whole(context))
        section("App", Measured.app(context))
        // What our engine for C# says: how long collections stop the game, and what they hold.
        section("C#", log?.let { file -> tail(file, SCRIPT_LINES, 300) { it.startsWith(SCRIPTS) } }.orEmpty().map { "  " + it.removePrefix(SCRIPTS) })
        // For a game that stands still this tells most, so it comes before all that is long.
        section("Running", running())
        // What Deviant's own parts have to say, first of all what they cannot do.
        section("Own", log?.let { file -> tail(file, OWN_LINES, 220, alike = 2, kind = ::opening) { it.startsWith("gamedeck: ") && !it.startsWith(SCRIPTS) && !DULL.containsMatchIn(it) && !DRIVERS.containsMatchIn(it) && !SIZED.containsMatchIn(it) } }.orEmpty().map { "  " + it.removePrefix("gamedeck: ") })
        // Apart from the rest, or these few lines of figures and what our parts cannot do would push each other out.
        section("Our parts' memory", log?.let { file -> tail(file, PART_LINES, 400, alike = 2, kind = ::opening) { SIZED.containsMatchIn(it) && !DULL.containsMatchIn(it) && !DRIVERS.containsMatchIn(it) } }.orEmpty().map { "  " + it.removePrefix("gamedeck: ") })
        section("Buttons", presses(context).written().lines().filter { it.isNotBlank() }.take(PRESS_LINES))
        val appId = started.substringBefore('\n').toIntOrNull() ?: 0
        // Its lines are long, and all of them go in the file of measurements: here the start and the end of them.
        val course = Course.lines(context)
        section("Course", (if (course.size <= 7) course else course.take(2) + course.takeLast(5)).map { it.take(700) })
        section("Memory", samples(context).written().lines().filter { it.isNotBlank() }.takeLast(MEMORY_LINES))
        section("Memory exactly", exactly(context, appId))
        section("Steam for this game", steamState(context, appId))
        val kept = earlier(context).written().lines()
        if (kept.first() != "${file(context).lastModified()}") section("An earlier run that ended badly", kept.drop(1))
        val system = android()
        val drivers = log?.let { file -> tail(file, DRIVER_LINES) { DRIVERS.containsMatchIn(it) } }.orEmpty() + system.filter(DRIVERS::containsMatchIn)
        section("Drivers", drivers.distinct().takeLast(DRIVER_LINES))
        section("Game's own log", engineLog(context)?.let { file -> tail(file, ENGINE_LINES) { it.isNotBlank() } }.orEmpty())
        fun steamLogs() {
            val steam = File(context.filesDir, "wine/prefix/drive_c/Program Files (x86)/Steam/logs")
            for (name in listOf("console_log.txt", "steamui_html.txt", "webhelper.txt", "bootstrap_log.txt")) {
                val file = File(steam, name)
                if (file.isFile) section("Steam $name", tail(file, STEAM_LINES, 160, ALIKE) { it.isNotBlank() })
            }
        }
        // A run through Steam is about Steam: what it says must not be what the limit cuts off.
        val throughSteam = "gamedeck-wait.exe" in started || "gamedeck-host.exe" in started || "steam.exe" in started
        if (throughSteam) steamLogs()
        section("Android", system.filter(TELLING::containsMatchIn).takeLast(LOGCAT_LINES))
        section("Log", log?.let { file -> tail(file, LOG_LINES, 160, ALIKE) { wanted(it) && !ERRORS.containsMatchIn(it) && !it.startsWith("gamedeck: ") } }.orEmpty())
        if (appId != 0) {
            // The names tell what a game is built with.
            val folder = Games.folder(context, appId)
            val names = folder.listFiles().orEmpty().sorted().take(FILES).joinToString { if (it.isDirectory) "${it.name}/" else it.name }
            if (names.isNotEmpty()) section("Files", listOf("  $names"))
        }
    }.let { clean(context, it) }.take(LIMIT)

    /** A report is sent to others: no sign-in may be in it, whatever printed one. */
    fun clean(context: Context, said: String) = cleaner(context)(said)

    /** The same for much text piece by piece: who the player is gets looked up only once. */
    fun cleaner(context: Context): (String) -> String {
        val names = names(context)
        return { said ->
            val hidden = said.replace(SIGN_INS, "<sign-in>").replace(STEAM_IDS, "<steam-id>")
                .replace(USER_FOLDERS, "$1<steam-id>").let(Secrets::hide)
            names.fold(hidden) { text, name -> text.replace(name, "<account>") }
        }
    }

    /** Neither may it say who the player is: Steam's logs name the account. */
    private fun names(context: Context): List<Regex> {
        val stores = listOf(Store.EPIC, Store.GOG).mapNotNull { StoreAccounts.load(context, it) }
        val names = listOfNotNull(SessionStore(context).load()?.account) + stores.flatMap { listOf(it.name, it.userId) }
        // A very short name is also part of ordinary words.
        return names.filter { it.length >= 3 }.map { Regex("\\b${Regex.escape(it)}\\b", RegexOption.IGNORE_CASE) }
    }

    /**
     * Unity games keep their own account of how far they got, and why they stopped. After a start that
     * went well they are told not to, see [Unity], and an account from before that would only mislead.
     */
    private fun engineLog(context: Context): File? {
        val started = file(context).lastModified()
        return File(context.filesDir, "wine/prefix/drive_c/users/steamuser/AppData/LocalLow").walkTopDown().maxDepth(3)
            .filter { it.name == "Player.log" && it.lastModified() >= started }.maxByOrNull { it.lastModified() }
    }

    /** Whether the game ran with a signed-in client, and what both sides said of each other. */
    private fun steamState(context: Context, appId: Int): List<String> {
        val prefix = File(context.filesDir, "wine/prefix/drive_c")
        val state = read(File(prefix, "gamedeck-steam.txt")).trim()
        val connection = File(prefix, "Program Files (x86)/Steam/logs/connection_log.txt")
        val logon = if (!connection.isFile) {
            emptyList()
        } else {
            tail(connection, 3) { "Log" in it || "U:1:" in it }.map { it.take(160) }
        }
        val game = if (appId > 0) engineLog(context) else null
        val said = game?.let { log -> tail(log, 3) { "steam" in it.lowercase() && ":" in it && "(" !in it } }.orEmpty()
        val why = SteamChoice.why(context, appId)
        val refused = if (appId > 0) LightSteam.refused(context, appId) else ""
        val own = when {
            appId <= 0 -> ""
            !Parts.choose(context, appId).steam -> ", the light one is off after a run that came to nothing"
            refused.isNotEmpty() -> ", no light one as $refused"
            else -> ""
        }
        return listOf("  script: ${state.ifEmpty { "nothing yet" }}${if (why.isEmpty()) "" else ", Valve's client for: $why"}$own") + SteamHost.report(context) + logon + said.map { "  game: ${it.trim().take(200)}" }
    }

    /**
     * What each program really takes: memory that several share counts by its part. The kernel goes
     * through all of a program's memory for this, so it is done only for a report.
     */
    private fun exactly(context: Context, appId: Int): List<String> {
        val lines = ArrayList<Pair<Long, String>>()
        val all = LongArray(3)
        for (process in File("/proc").listFiles().orEmpty()) {
            val pid = process.name.toIntOrNull() ?: continue
            val name = read(File(process, "cmdline")).split('\u0000').firstOrNull { it.endsWith(".exe", ignoreCase = true) } ?: continue
            val rollup = read(File(process, "smaps_rollup"))
            val state = Savings.of(context, pid)
            val now = longArrayOf(count(rollup, "Pss"), count(rollup, "SwapPss"), state["disk"] ?: 0L)
            for (i in all.indices) all[i] += now[i]
            val way = if (state.isEmpty()) ", not looked after" else ", way ${state["way"]}, ${(state["left"] ?: 0L) shr 10} MB may still be written" +
                (if (state["crowded"] == 1L) ", no room to compress, ${state["gap"]} ms between writes" else "") +
                // What could be pages of the game's files in place of copies of them.
                (if ((state["read"] ?: 0L) > 0) ", read ${state["read"]!! shr 10} MB in large pieces, ${(state["alike"] ?: 0L) shr 10} of it in step with the file" else "")
            lines += now.sum() to "  ${name.substringAfterLast('\\').substringAfterLast('/')}: ${now[0] shr 10} MB, " +
                "${now[1] shr 10} compressed, ${now[2] shr 10} on the disk$way" + (if ((state["wrote"] ?: 0L) > 0) ", ${Savings.disk(state)}" else "") + Savings.paced(state).let { if (it.isEmpty()) "" else ", $it" } +
                Savings.taken(state).let { if (it.isEmpty()) "" else ", $it" }
        }
        if (lines.isEmpty()) return emptyList()
        val textures = Savings.ofTextures(context, appId)
        return listOf(
            "  all: ${all[0] shr 10} MB, ${all[1] shr 10} compressed, ${all[2] shr 10} on the disk; ${all.sum() shr 10} without saving; ${free(context)} free",
        ) + lines.sortedByDescending { it.first }.take(PROGRAMS).map { it.second } +
            if (textures.isEmpty()) emptyList() else listOf("  graphics, told ${Savings.texturesAge(context, appId) ?: 0} s ago: " + textures.filterKeys { it != "at" }.entries.joinToString { (name, number) ->
                if (name in Savings.TEXTURE_COUNTS) "$name $number" else "$name ${number shr 10} MB"
            })
    }

    /** Windows' own libraries say little, except the ones for graphics. */
    private fun wanted(line: String) = (": builtin" !in line || "vulkan" in line) && NOISE.none { it in line }

    /** The Windows programs alive now, the game's own first, and what each of their threads is waiting in. */
    private fun running(): List<String> = File("/proc").listFiles().orEmpty().mapNotNull { process ->
        val command = read(File(process, "cmdline")).split('\u0000')
        val path = command.firstOrNull { it.endsWith(".exe", ignoreCase = true) }
            ?: command.firstOrNull { ".exe" in it } ?: return@mapNotNull null
        val name = path.substringAfterLast('\\').substringAfterLast('/').take(40)
        val threads = File(process, "task").listFiles().orEmpty().map { thread ->
            // The state is the first letter after the thread's name, which is in brackets.
            val state = read(File(thread, "stat")).substringAfterLast(") ").take(1)
            "$state:${read(File(thread, "wchan")).trim()}"
        }
        val summary = threads.groupingBy { it }.eachCount().entries.sortedByDescending { it.value }
            .joinToString(" ") { "${it.key}x${it.value}" }
        val held = read(File(process, "status")).lineSequence().firstOrNull { it.startsWith("VmRSS:") }
            ?.filter(Char::isDigit)?.toLongOrNull() ?: 0L
        (name.lowercase() in SYSTEM) to "  $name ${held shr 10} MB: ${summary.take(120)}"
    }.sortedBy { it.first }.take(PROGRAMS).map { it.second }

    /** What the system logged about this app: the graphics driver speaks here, and so do crashes. */
    private fun android(): List<String> = try {
        val logcat = Runtime.getRuntime().exec(arrayOf("logcat", "-d", "-v", "brief", "-t", "3000"))
        logcat.inputStream.bufferedReader().useLines { all ->
            all.filter { line -> !line.startsWith("V/") && "avc:" !in line && (TELLING.containsMatchIn(line) || DRIVERS.containsMatchIn(line)) }
                .map { it.take(250) }.toList()
        }
    } catch (e: IOException) {
        listOf(e.toString())
    }

    /** Where the first crash happened: the registers and the calls that led there, as Wine's debugger tells them. */
    private fun crash(log: File): List<String> = log.useLines { all ->
        all.dropWhile { !it.startsWith("Unhandled exception:") }.drop(1)
            .takeWhile { !it.startsWith("Modules:") && !it.startsWith("Threads:") }
            .filter { it.isNotBlank() && !ERRORS.containsMatchIn(it) }.take(CRASH_LINES).map { it.take(160) }.toList()
    }

    private fun read(file: File) = try {
        file.readText()
    } catch (e: IOException) {
        ""
    }

    /** The first words of a line of our own parts, which tell what it is about. */
    private fun opening(line: String) = line.split(' ').take(4).joinToString(" ")

    /**
     * The last [count] lines that are [wanted], and only the last [alike] of those that are of one [kind]
     * and differ in nothing but numbers.
     */
    private fun tail(file: File, count: Int, length: Int = 300, alike: Int = count, kind: (String) -> String = { it }, wanted: (String) -> Boolean): List<String> {
        val lines = ArrayDeque<Pair<String, String>>()
        file.useLines { all ->
            for (raw in all) {
                // Zero bytes are what a phone that went off leaves of the last lines.
                val line = raw.replace("\u0000", "")
                if (line.isEmpty() && raw.isNotEmpty() || !wanted(line)) continue
                val sort = if (alike < count) kind(line).replace(NUMBERS, "0") else ""
                if (alike < count && lines.count { it.first == sort } >= alike) lines.remove(lines.first { it.first == sort })
                if (lines.size == count) lines.removeFirst()
                lines.addLast(sort to line.take(length))
            }
        }
        return lines.map { it.second }
    }

    /** What Android's own game settings are set to: some phones run at full speed only in one of them. */
    private fun gameMode(context: Context): String {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.S) return ""
        return when (context.getSystemService(GameManager::class.java)?.gameMode) {
            GameManager.GAME_MODE_STANDARD -> ", game mode standard"
            GameManager.GAME_MODE_PERFORMANCE -> ", game mode performance"
            GameManager.GAME_MODE_BATTERY -> ", game mode battery"
            else -> ", no game mode"
        }
    }

    private fun file(context: Context) = File(context.filesDir, "last-command")
}
