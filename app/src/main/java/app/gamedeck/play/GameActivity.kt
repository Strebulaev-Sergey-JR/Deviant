package app.gamedeck.play

import app.gamedeck.Mods
import app.gamedeck.local.ImportJob
import app.gamedeck.local.ImportService
import app.gamedeck.local.ImportTransfer
import app.gamedeck.local.Installation
import app.gamedeck.local.OwnRules
import app.gamedeck.Look
import android.Manifest
import android.app.Activity
import android.app.ActivityManager
import android.app.AlertDialog
import android.app.ApplicationExitInfo
import android.content.Context
import android.content.Intent
import android.content.pm.ApplicationInfo
import android.content.pm.PackageManager
import android.content.res.ColorStateList
import android.graphics.Color
import android.media.AudioAttributes
import android.media.AudioFocusRequest
import android.media.AudioManager
import android.net.ConnectivityManager
import android.os.Build
import android.os.Bundle
import android.os.Process
import android.os.SystemClock
import android.system.Os
import android.system.OsConstants
import android.util.Log
import android.view.Display
import android.view.Gravity
import android.view.InputDevice
import android.view.KeyEvent
import android.view.MotionEvent
import android.view.View
import android.view.WindowInsets
import android.view.WindowManager
import android.view.inputmethod.InputMethodManager
import android.widget.Button
import android.widget.FrameLayout
import android.widget.ImageButton
import android.widget.ImageView
import android.widget.ProgressBar
import android.widget.TextView
import android.window.OnBackInvokedDispatcher
import app.amphora.sdk.internal.driver.WineDriver
import app.gamedeck.CSharp
import app.gamedeck.DownloadQueue
import app.gamedeck.DownloadService
import app.gamedeck.Explained
import app.gamedeck.Game
import app.gamedeck.Games
import app.gamedeck.Images
import app.gamedeck.Language
import app.gamedeck.LogFile
import app.gamedeck.Memory
import app.gamedeck.Phone
import app.gamedeck.R
import app.gamedeck.Ready
import app.gamedeck.Savings
import app.gamedeck.Session
import app.gamedeck.ShellActivity
import app.gamedeck.WindowsRuntime
import app.gamedeck.Wine
import app.gamedeck.goFullscreen
import app.gamedeck.notice
import app.gamedeck.px
import app.gamedeck.ask
import app.gamedeck.showFullscreen
import app.gamedeck.steam.ChatAlerts
import app.gamedeck.steam.ChatWatch
import app.gamedeck.steam.Voice
import app.gamedeck.stores.PlayLog
import app.gamedeck.stores.Secrets
import app.gamedeck.stores.LauncherKind
import app.gamedeck.stores.StoreLaunch
import app.gamedeck.stores.epic.EpicLaunch
import java.util.concurrent.TimeUnit
import java.util.concurrent.CountDownLatch
import java.io.File
import java.io.IOException
import java.net.SocketException
import java.net.SocketTimeoutException
import java.net.UnknownHostException
import javax.net.ssl.SSLException
import kotlin.concurrent.thread
import kotlin.math.roundToInt

/**
 * A running game. It has a process of its own (see the manifest): Wine's display driver can start
 * only once in a process and ends the process when the game's desktop closes.
 */
class GameActivity : Activity(), Desktop.Events {
    private lateinit var root: FrameLayout
    private lateinit var status: View
    private var images: Images? = null
    private lateinit var wine: Wine
    lateinit var settings: GameSettings
        private set
    var appId = 0
        private set
    private var social: GameChat? = null
    private lateinit var parts: Parts.Choice
    @Volatile private var trial: Trial? = null
    private var putAway: PutAway? = null
    private var desktop: Desktop? = null
    private var pointer: Pointer? = null
    private var screenPad: ScreenPad? = null
    private val presses = Presses(Press.all.map { it.name.removePrefix("KEYCODE_") })
    private var gamepads: Gamepads? = null
    private var tilt: Tilt? = null
    private var menu: GameMenu? = null
    private var meter: Meter? = null
    private var editor: PadEditor? = null
    private var shown = false
    /** How far the game is moved up, so that what is typed into can be seen over the keyboard. */
    private var raised = 0
    private var typing = false
    @Volatile private var paused = false
    @Volatile private var rested = false
    @Volatile private var visible = false

    /** Come back to: the game stays stopped until the player is out of the menu. */
    private var waitsForPlayer = false

    /** Whether this screen has been out of sight. */
    private var wasAway = false

    /** From when on a game that was stopped has a picture again. */
    private var pictureFrom = 0L
    private var audio: AudioFocusRequest? = null

    override fun attachBaseContext(base: Context) = super.attachBaseContext(Language.wrap(base))

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        // Touches and controllers come in on this thread, and wait for nothing the game computes.
        Process.setThreadPriority(Process.THREAD_PRIORITY_URGENT_DISPLAY)
        Look.apply(this)
        // Nothing of it would be seen behind the game, and drawing it would cost frames.
        window.setBackgroundDrawable(null)
        // Android brings this screen back when the game's process ends. That must not start it again.
        val launch = intent.getLongExtra(EXTRA_LAUNCH, 0)
        val marker = File(cacheDir, "last-launch")
        if (savedInstanceState != null || (marker.isFile && marker.readText() == launch.toString())) {
            finish()
            Process.killProcess(Process.myPid())
            return
        }
        // A notification of a talk or a call that outlived its game is no start of one: over to the app.
        if (launch == 0L) {
            startActivity(
                Intent(intent).setClass(this, ShellActivity::class.java)
                    .setFlags(Intent.FLAG_ACTIVITY_REORDER_TO_FRONT or Intent.FLAG_ACTIVITY_SINGLE_TOP),
            )
            finish()
            // Left alive, the process would pass for a running game.
            if (!started) Process.killProcess(Process.myPid())
            return
        }
        started = true
        marker.writeText(launch.toString())
        appId = intent.getIntExtra(EXTRA_APP, 0)
        // Read by the library if this process ends without the player having asked.
        lastRun(this).writeText("$appId\n${title()}")
        windowMark(this).delete()

        // An installer is used by touching it, with nothing drawn over its buttons.
        settings = if (installing) GameSettings(controls = Controls.HIDDEN, touch = Touch.DIRECT) else GameSettings.load(this, appId)
        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        root = FrameLayout(this).apply {
            setBackgroundColor(Color.BLACK)
            setOnApplyWindowInsetsListener { _, insets ->
                keyboard(insets.getInsets(WindowInsets.Type.ime()).bottom)
                insets
            }
        }
        if (installing) mark(ImportJob.STARTED)
        status = layoutInflater.inflate(R.layout.game_status, root, false)
        status.findViewById<TextView>(R.id.start_name).text = title()
        status.findViewById<View>(R.id.start_cancel).setOnClickListener { askToCancel() }
        intent.getStringExtra(EXTRA_ART)?.let { art ->
            images = Images(File(cacheDir, "art")).also { it.header(status.findViewById(R.id.start_art), appId, art) }
        }
        root.addView(status)
        setContentView(root)
        social = GameChat(this, root).also { it.take(intent) }
        goFullscreen(underCamera = true)
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
            onBackInvokedDispatcher.registerOnBackInvokedCallback(OnBackInvokedDispatcher.PRIORITY_DEFAULT, ::goBack)
        }
        startForegroundService(Intent(this, GameService::class.java).putExtra(GameService.EXTRA_TITLE, title()))
        if (!installing) askForMicrophone()
        // Getting ready is when most memory is wanted. A moment, for the library to be out of sight first.
        root.postDelayed(closeLibrary, CLOSE_LIBRARY_AT_START)
        Thread(::prepare, "prepare").start()
    }

    /** What the sound driver is told of the microphone, in the live file. */
    private fun microphone(of: GameSettings) = "mic=${if (of.mic) of.micVolume else 0}\nclean=${if (of.micClean) 1 else 0}\n"

    /**
     * Asks once, ever, for the games that listen to the player. The start goes on meanwhile; without
     * leave Windows has no microphone.
     */
    private fun askForMicrophone() {
        if (checkSelfPermission(Manifest.permission.RECORD_AUDIO) == PackageManager.PERMISSION_GRANTED) return
        val prefs = getSharedPreferences("microphone", Context.MODE_PRIVATE)
        if (prefs.getBoolean("asked", false)) return
        prefs.edit().putBoolean("asked", true).apply()
        microphoneAsked = CountDownLatch(1)
        requestPermissions(arrayOf(Manifest.permission.RECORD_AUDIO), MICROPHONE_FOR_GAME)
    }

    /** There while the player is asked for the microphone: Windows looks for one only once, at its start. */
    @Volatile private var microphoneAsked: CountDownLatch? = null

    fun title() = intent.getStringExtra(EXTRA_TITLE) ?: getString(R.string.app_name)

    /** Whether what runs is the installer of a game the player is adding. */
    private val installing get() = intent.hasExtra(EXTRA_INSTALL)

    /** Called off: what the installer has made so far is not to be taken for a game. */
    private fun calledOff() {
        if (installing) mark(ImportJob.CALLED_OFF)
    }

    /** Notes for the app's process what became of the installer. */
    private fun mark(name: String) {
        ImportJob.current(this)?.let { File(it.folder(this), name).createNewFile() }
    }

    private fun say(text: String) = runOnUiThread {
        // What is still getting ready has nothing more to say once the player has turned away.
        if (cancelled) return@runOnUiThread
        status.findViewById<TextView>(R.id.start_step).text = text
        Log.i(TAG, text)
    }

    /** The parts of a start, as many of them as this one has. */
    private enum class Stage { SIGN_IN, WINDOWS, CLIENT, GAME }

    @Volatile private var stages = listOf(Stage.WINDOWS, Stage.GAME)

    /** Says how far the start has got. */
    private fun reached(stage: Stage) = runOnUiThread {
        if (cancelled) return@runOnUiThread
        val number = stages.indexOf(stage) + 1
        status.findViewById<TextView>(R.id.start_count).text = getString(R.string.step_of, number, stages.size)
        status.findViewById<ProgressBar>(R.id.start_bar).run {
            max = stages.size
            // Only what is done: the stage that has just begun is still to come.
            progress = number - 1
        }
    }

    /** The start screen as it is shown for other waits: nothing to count, and nothing to call off. */
    private fun waiting(words: Int) {
        hideProgress()
        say(getString(words))
        status.visibility = View.VISIBLE
    }

    private fun hideProgress() {
        for (id in listOf(R.id.start_count, R.id.start_bar, R.id.start_cancel)) status.findViewById<View>(id).visibility = View.GONE
    }

    /** The player has called the start off, or the game has not started at all. */
    @Volatile private var cancelled = false
    private var failed = false

    /**
     * Ends a start on its way. What has been downloaded is kept, and whatever was cut off half done is
     * done again at the next start: the game may take this process with it at any time anyway.
     */
    private fun cancelStart() {
        if (cancelled || shown) return
        calledOff()
        lastRun(this).delete()
        trial?.left()
        trial = null
        // The library is what is gone back to.
        root.removeCallbacks(closeLibrary)
        waiting(R.string.closing)
        cancelled = true
        Thread {
            // Before this process has Windows to itself, any that runs is being made ready by the library.
            val ours = ::wine.isInitialized
            resumeGame()
            if (ours) wine.stop()
            light?.finish()
            leave(ours)
        }.start()
    }

    /** Everything slow that has to be there before the game's desktop can start. */
    private fun prepare() {
        // Test builds can show what is over a game without having one, to take pictures of it.
        if (debuggable && intent.getBooleanExtra(EXTRA_LOOK, false)) {
            runOnUiThread {
                showDesktop()
                reveal()
            }
            return
        }
        try {
            say(getString(R.string.starting))
            Parts.judge(this, File(filesDir, "wine/wine.log"))
            parts = Parts.choose(this, appId)
            val trialHost = wantsSteam() && settings.steamHost
            val signsIn = wantsSteam() && parts.steam && !trialHost
            val opensSteam = intent.getBooleanExtra(EXTRA_STEAM, false)
            fun stagesWith(client: Boolean) = listOfNotNull(
                Stage.SIGN_IN.takeIf { signsIn }, Stage.WINDOWS, Stage.CLIENT.takeIf { client }, Stage.GAME,
            )
            stages = stagesWith(opensSteam || wantsSteam() && (!parts.steam || trialHost))
            if (signsIn) {
                reached(Stage.SIGN_IN)
                say(getString(R.string.signing_in_steam))
                // A mod may ask Steam for what the game itself never does, such as playing with others,
                // which only Valve's client can answer: also where there is little memory.
                if (!settings.fullSteam && !Mods.loaded(this, appId)) light = LightSteam.begin(applicationContext, appId)
                light?.let(asks::serve)
            }
            // Where the light Steam will not do, Valve's client is one stage more.
            stages = stagesWith(opensSteam || besideSteam)
            if (cancelled) return
            reached(Stage.WINDOWS)
            // Perhaps this is all being made ready already, while the game downloads.
            fun windows(more: Map<String, String>) = Wine(
                this,
                withLoader(variables() + more),
                store = if (besideSteam || intent.getBooleanExtra(EXTRA_STEAM, false)) Wine.STEAM else appId.toString(),
                saving = settings.saveMemory && !without(Own.SAVING),
            )
            Ready.alone(this, ::say) {
                WindowsRuntime.install(this, ::say)
                wine = windows(emptyMap())
                // Whatever an earlier game left running would hold on to the old desktop.
                wine.stop()
                if (!installing) Installation.seal(this)
                // An update of the game may have put its own files where a mod's were.
                if (!installing && appId != 0) {
                    try {
                        Mods.apply(this, appId)
                    } catch (e: IOException) {
                        Log.w(TAG, "the mods of $appId could not all be put in place", e)
                    }
                    loader = Mods.overrides(this, appId)
                }
                Savings.tidy(this)
                // The trial of the hosted library, where it is asked for and can be.
                val why = if (trialHost) SteamHost.whyNot(this, wine) else null
                hosted = trialHost && why == null
                SteamHost.clear(wine, why)
                if (!settings.saveMemory) Savings.textures(this, appId).deleteRecursively()
                SteamClient.tidy(wine)
                if (!besideSteam && !intent.getBooleanExtra(EXTRA_STEAM, false)) SteamClient.leave(this, wine)
                // Only the first making of the folder takes long, and only then is that said.
                say(getString(if (wine.made) R.string.preparing_windows_again else R.string.preparing_windows))
                Room.make(applicationContext)
                wine.prepare()
            }
            // Our engine for C#, where it is for this game. Steam's own window and the programs of tests are none.
            if (!installing && !intent.getBooleanExtra(EXTRA_STEAM, false) && !(debuggable && intent.hasExtra(EXTRA_PROGRAM))) {
                engine = try {
                    CSharp.launch(this, appId, ::say) { cancelled }
                } catch (e: CSharp.Refused) {
                    // Nothing is started, and a report is to say why.
                    Report.started(this, appId, emptyList(), settings, parts, e.said)
                    throw e
                }
            }
            if (cancelled) return
            engine?.let { wine = windows(it.variables) }
            writeNameServers()
            if (appId > 0) Games.dropInstallers(this, appId)
            if (cancelled) return
            // What Steam itself would do before the first start.
            if (appId > 0 && !installing && !intent.getBooleanExtra(EXTRA_STEAM, false)) {
                try {
                    InstallScripts.run(this, wine, appId) { say(getString(R.string.installing_extras)) }
                } catch (e: IOException) {
                    Log.w(TAG, "the install scripts of $appId could not be carried out", e)
                }
            }
            if (cancelled) return
            // The installers the game brought along, also of one that no install script names.
            if (appId != 0 && !installing && !intent.getBooleanExtra(EXTRA_STEAM, false)) {
                try {
                    Redistributables.run(wine, Games.folder(this, appId)) { say(getString(R.string.installing_extras)) }
                } catch (e: IOException) {
                    Log.w(TAG, "the installers of $appId could not be run", e)
                }
            }
            if (cancelled) return
            // What a store other than Steam needs done, and what it gives the program.
            if (appId < 0) storeArguments = StoreLaunch.prepare(this, wine, appId) { say(getString(R.string.installing_launcher, it)) }
            if (cancelled) return
            reached(if (opensSteam || besideSteam) Stage.CLIENT else Stage.GAME)
            val command = command()
            runOnUiThread { if (!isDestroyed && !cancelled) start(command.first, command.second) }
        } catch (e: Exception) {
            Log.e(TAG, "could not start", e)
            fail(e)
        }
    }

    /** What [CSharp] has for this start, or null for a game without C#. */
    private var engine: CSharp.Launch? = null

    /** A mod loader beside the game's program is let in, for this game. */
    private fun withLoader(variables: Map<String, String>): Map<String, String> {
        val loader = loader ?: return variables
        return variables + ("WINEDLLOVERRIDES" to "${variables["WINEDLLOVERRIDES"] ?: Wine.OVERRIDES};$loader")
    }

    private var loader: String? = null

    private val debuggable get() = applicationInfo.flags and ApplicationInfo.FLAG_DEBUGGABLE != 0

    private fun variables(): Map<String, String> {
        val variables = HashMap<String, String>()
        variables["WINE_ANDROID_SOCKET"] = "gamedeck-${Process.myPid()}"
        // No game's own engine for C# is ever loaded, also not of one started from Steam's window.
        // A start with ours puts its own word in this one's place.
        variables["WINEDLLOVERRIDES"] = "${Wine.OVERRIDES};*mono-2.0-bdwgc=;*mono="
        variables["WINE_ANDROID_RESOLV_CONF"] = File(filesDir, "wine/resolv.conf").path
        if (!settings.fastSync || without(Own.FAST_SYNC)) variables["WINEFSYNC"] = "0"
        if (settings.fastCores) fastCores()?.let { variables["WINE_CPU_TOPOLOGY"] = it }
        if (without(Own.CORES) && fewCoresTried) variables["WINE_CPU_TOPOLOGY"] = fewCores()
        if (settings.avx || without(Own.AVX)) variables["GAMEDECK_CPU_AVX"] = "1"
        if (outOfOrder && !besideSteam) variables += FAST_TRANSLATION
        if (settings.shortQueue) {
            variables["GAMEDECK_SHORT_QUEUE"] = "1"
        }
        // Off with the saving of memory, as the switch is hidden there.
        if (settings.saveMemory && !without(Own.SAVING) && settings.smallTextures) variables["GAMEDECK_TEXTURE_SMALL"] = "1"
        settings.textures.skipped?.let { variables["GAMEDECK_TEXTURE_SKIP"] = it }
        // Wine's driver reads its limit once. Where our Direct3D drew the last time, it keeps the limit by
        // itself, which can also be raised while the game runs.
        driverLimit?.value?.let { variables["WINE_ANDROID_FRAME_RATE"] = it }
        writeLive("fps=${frames(settings.frameLimit)}\nqueue=${if (settings.shortQueue) 1 else 0}\nvolume=${settings.volume}\n${microphone(settings)}")
        driverMark.delete()
        // The graphics driver reads it too, for the games that draw without our Direct3D.
        variables["GAMEDECK_LIVE_FILE"] = liveFile.path
        variables["GAMEDECK_LIVE"] = Wine.windowsPath(liveFile)
        variables["WINE_ANDROID_SCREEN_RATE"] = rate.forWindows.toString()
        if (appId > 0) {
            // What Steam itself sets for a game it starts.
            variables["SteamAppId"] = appId.toString()
            variables["SteamGameId"] = appId.toString()
        }
        light?.let { variables += it.variables }
        if (besideSteam || intent.getBooleanExtra(EXTRA_STEAM, false)) variables["GAMEDECK_PAD"] = SteamSignIn.hex(SteamSignIn.pad)
        // Test builds can be told more from outside, such as which graphics driver to use.
        if (debuggable) {
            intent.getStringExtra(EXTRA_VARIABLES)?.split(';')?.filter { '=' in it }?.forEach {
                variables[it.substringBefore('=')] = it.substringAfter('=')
            }
        }
        return variables
    }

    private val outOfOrder by lazy {
        settings.fastTranslation && !without(Own.TRANSLATION) && !Facts.of(this, appId).order
    }

    /** Whether there are more cores than a game gets that is shown few, and the player has not chosen. */
    private val fewCoresTried get() = !settings.fastCores && Runtime.getRuntime().availableProcessors() > FEW_CORES

    /** Four cores as Wine wants them listed, the fastest where they can be told apart. */
    private fun fewCores(): String {
        val cores = fastest()?.takeIf { it.size >= FEW_CORES }?.takeLast(FEW_CORES) ?: (0 until FEW_CORES).toList()
        return "${cores.size}:${cores.joinToString(",")}"
    }

    /** Whether the program chosen for this start could also be told to draw with Direct3D 11. */
    private var couldDrawOlder = false

    /** Whether this start runs a program of the game's own, which can be told another version of Windows. */
    private var programChosen = false

    /** Whether this start leaves [part] out after a start that came to nothing, see [Parts]. */
    private fun without(part: Own) = ::parts.isInitialized && part in parts.without

    /** What this start has of what may be left out next time. */
    private fun took(): Set<Own> = listOfNotNull(
        Own.STEAM.takeIf { light != null },
        Own.AVX.takeIf { !settings.avx },
        Own.FAST_SYNC.takeIf { settings.fastSync },
        Own.TRANSLATION.takeIf { outOfOrder },
        Own.DIRECT3D.takeIf { couldDrawOlder },
        Own.SAVING.takeIf { settings.saveMemory && !Memory.little(this) },
        Own.CORES.takeIf { fewCoresTried },
        Own.OLD_WINDOWS.takeIf { programChosen },
        Own.RESOLUTION.takeIf { settings.screen == Screen.AUTO && autoScreen(this) != Screen.LOW },
    ).filterNot(::without).toSet()

    /** What the game wants shown over it. */
    private val asks = GameAsks(this)

    fun openFriends() = social?.openFriends()

    fun openPage(address: String) = social?.openPage(address)

    val panelOpen get() = social?.covering == true

    /** Deviant's own light Steam, for a game that it can answer. */
    private var light: LightSteam? = null

    private fun wantsSteam() = appId > 0 && settings.steam && Facts.of(this, appId).steam

    /** Whether our own program hosts Valve's library in place of the client, see [SteamHost]. */
    private var hosted = false

    /** Whether Valve's client runs beside the game. */
    private val besideSteam by lazy { light == null && wantsSteam() }

    /** What to run, and the folder to run it in. */
    private fun command(): Pair<List<String>, File> {
        if (debuggable) {
            intent.getStringExtra(EXTRA_PROGRAM)?.let { return it.split('|') to wine.prefix }
        }
        intent.getStringExtra(EXTRA_INSTALL)?.let { return installerCommand(File(it)) }
        if (intent.getBooleanExtra(EXTRA_STEAM, false)) {
            SteamClient.install(this, wine, ::say)
            return SteamClient.open(this, wine, signIn()) to wine.prefix
        }
        // EA's games have no files of their own here: its launcher brings them and starts them.
        if (appId < 0 && EpicLaunch.launcher(this, appId) == LauncherKind.EA) {
            val address = EpicLaunch.eaAddress(this, appId, storeArguments)
            return listOf(START, "/wait", address) to Games.folder(this, appId)
        }
        val start = Programs.choose(this, appId, settings, intent.getBooleanExtra(EXTRA_OFFLINE, false))?.let {
            val fast = fastest()?.size ?: Runtime.getRuntime().availableProcessors()
            val arguments = "${it.arguments} ${intent.getStringExtra(EXTRA_JOIN).orEmpty()}".trim()
            var said = Unity.arguments(it.program, arguments, fast, quiet = !parts.cameToNothing && !Pace.detailed(this))
            // Where Direct3D 12 cannot draw, a game that can also draw with 11 is told to.
            val older = Renderer.older(it.program, said)
            if (Phone.olderChip || !Phone.drawsOwn(this)) {
                said = older
            } else {
                couldDrawOlder = older != said
                if (without(Own.DIRECT3D)) said = older
            }
            Programs.Start(it.program, said, it.folder)
        } ?: throw Explained(getString(R.string.no_program))
        if (Pe.sixteenBit(start.program)) throw Explained(getString(R.string.failed_sixteen_bit))
        if (appId != 0) {
            programChosen = true
            try {
                WindowsVersion.set(wine, start.program.name, without(Own.OLD_WINDOWS))
            } catch (e: IOException) {
                Log.w(TAG, "could not set the version of Windows for ${start.program.name}", e)
            }
        }
        light?.let { return it.start(wine, start.program, start.arguments, start.folder, this::askWhichSaves) to start.folder }
        if (besideSteam) {
            SteamClient.install(this, wine, ::say)
            if (hosted) {
                steamStarts = true
                return SteamHost.play(this, wine, start.program, gameVariables(), start.arguments, start.folder) to start.folder
            }
            val signIn = signIn()
            steamStarts = true
            browser = SteamBrowser(applicationContext, start.program.name, appId)
            return SteamClient.play(this, wine, start.program, gameVariables(), start.arguments, start.folder, signIn) to start.folder
        }
        return listOf(Wine.windowsPath(start.program)) + split(start.arguments) + storeArguments to start.folder
    }

    private fun installerCommand(installer: File): Pair<List<String>, File> {
        // Test builds can have an installer go by itself.
        val given = if (debuggable) intent.getStringExtra(EXTRA_INSTALL_ARGUMENTS)?.let(::split).orEmpty() else emptyList()
        if (Pe.sixteenBit(installer)) throw Explained(getString(R.string.failed_sixteen_bit))
        val path = Wine.windowsPath(installer)
        val command = if (installer.name.endsWith(".msi", ignoreCase = true)) listOf(MSIEXEC, "/i", path) else listOf(path)
        return command + given to (installer.parentFile ?: wine.prefix)
    }

    /** It can carry a sign-in: never logged, and hidden from reports. */
    private var storeArguments = emptyList<String>()

    /** Gives the client the sign-in made in the app. Without that it still asks for one itself. */
    private fun signIn(): List<String> {
        say(getString(R.string.signing_in_steam))
        // Test builds can be told whom to sign in, having nobody signed in to the app.
        val given = if (!debuggable) null else intent.getStringExtra(EXTRA_SIGN_IN)?.split(':')
            ?.let { (account, steamId, token) -> Session(account, steamId, token) }
        return try {
            SteamSignIn.hand(this, wine, given)
        } catch (e: Exception) {
            Log.e(TAG, "could not sign Steam in", e)
            emptyList()
        }
    }

    /** Settings for the game's own process only: Steam beside it keeps the careful ones. */
    private fun gameVariables(): Map<String, String> =
        wine.caches(appId.toString()) + if (outOfOrder) FAST_TRANSLATION else emptyMap()

    /** The fastest cores, as Wine wants them listed, or null where all are alike. */
    private fun fastCores(): String? = fastest()?.let { "${it.size}:${it.joinToString(",")}" }

    private fun fastest(): List<Int>? {
        val speeds = (0 until Runtime.getRuntime().availableProcessors()).map { core ->
            try {
                File("/sys/devices/system/cpu/cpu$core/cpufreq/cpuinfo_max_freq").readText().trim().toLong()
            } catch (e: Exception) {
                return null
            }
        }
        val slowest = speeds.minOrNull() ?: return null
        return speeds.indices.filter { speeds[it] > slowest }.takeIf { it.size >= 2 }
    }

    /** Windows programs look up addresses themselves and need to know whom to ask. */
    private fun writeNameServers() {
        val connectivity = getSystemService(ConnectivityManager::class.java)
        val servers = connectivity.getLinkProperties(connectivity.activeNetwork)?.dnsServers.orEmpty()
        val file = File(filesDir, "wine/resolv.conf")
        file.writeText(servers.mapNotNull { it.hostAddress?.substringBefore('%') }.joinToString("") { "nameserver $it\n" })
    }

    private fun screenSize(): Pair<Int, Int> {
        val metrics = android.util.DisplayMetrics()
        @Suppress("DEPRECATION")
        getSystemService(android.hardware.display.DisplayManager::class.java).getDisplay(Display.DEFAULT_DISPLAY)
            .getRealMetrics(metrics)
        return maxOf(metrics.widthPixels, metrics.heightPixels) to minOf(metrics.widthPixels, metrics.heightPixels)
    }

    private fun desktopSize(): Pair<Int, Int> {
        val (width, height) = screenSize()
        // Few lines, so that an installer's buttons are large enough to be hit.
        if (installing) return (INSTALL_LINES.toFloat() * width / height / 8).roundToInt() * 8 to INSTALL_LINES
        val picture = if (settings.screen == Screen.AUTO && without(Own.RESOLUTION)) Screen.LOW else settings.screen
        return pictureSize(width, height, picture, Phone.olderChip)
    }

    private val rate by lazy { Rate(this, settings.frameLimit) }

    private fun askForRate() {
        desktop?.frameRate = rate.now
        window.attributes = window.attributes.also { it.preferredDisplayModeId = rate.mode }
    }

    /** The game's desktop on the screen, and what the player controls it with. */
    private fun showDesktop(): Desktop {
        val (width, height) = desktopSize()
        val desktop = Desktop(applicationContext, width, height, rate.now, this)
        this.desktop = desktop
        val pointer = Pointer(this, desktop)
        this.pointer = pointer
        root.addView(desktop.root, 0, FrameLayout.LayoutParams(width, height))
        root.addView(pointer, FrameLayout.LayoutParams(-1, -1))
        root.addOnLayoutChangeListener { _, _, _, _, _, _, _, _, _ -> root.post(::fit) }
        root.post(::fit)
        askForRate()
        dim()
        showControls()
        // Over the pointer and the drawn buttons, so that it can be pressed; under the way into the menu.
        status.bringToFront()
        addMenuButton()
        return desktop
    }

    private fun start(command: List<String>, folder: File) {
        val desktop = showDesktop()
        try {
            // The driver in this process and the programs find each other by this name.
            Os.setenv("WINE_ANDROID_SOCKET", "gamedeck-${Process.myPid()}", true)
            WineDriver.start(File(WindowsRuntime.folder(this), "lib/wine/aarch64-unix"), desktop)
        } catch (e: UnsatisfiedLinkError) {
            fail(e)
            return
        }
        gamepads = Gamepads(this).also {
            it.set(settings)
            it.changed = ::showControls
            it.start()
        }
        // The controller on the screen is plugged in only now that there is something to plug it into.
        showControls()
        askForSound()

        if (!steamStarts) reached(Stage.GAME)

        // The player may have left while everything was getting ready.
        if (!visible) pause()

        Report.started(this, appId, command.map(Secrets::hide), settings, parts, engine?.said)
        Flight.record(applicationContext)
        // Steam's own window and the programs of the tests are no game to judge the parts by.
        if (appId != 0 && !installing && !(debuggable && intent.hasExtra(EXTRA_PROGRAM))) {
            trial = Parts.begin(this, appId, took(), steamStarts, engine != null)
            if (!visible) trial?.left()
        }
        Thread({
            // Its programs take over how urgent the thread that starts them is, and this screen's own is more so.
            Process.setThreadPriority(Process.THREAD_PRIORITY_DEFAULT)
            val code = try {
                // A player who is not looking is not waited for long.
                microphoneAsked?.await(MICROPHONE_WAIT, TimeUnit.SECONDS)
                wine.startDesktop(desktop.width, desktop.height, command, folder).waitFor()
            } catch (e: IOException) {
                fail(e)
                return@Thread
            }
            Log.i(TAG, "the desktop ended with $code")
            if (installing) {
                // An installer often hands over to another program and ends before the work is done.
                while (WinePrograms.installing()) Thread.sleep(1000)
                mark(ImportJob.ENDED)
                lastRun(this).delete()
                leave()
                return@Thread
            }
            trial?.ended()
            light?.finish()
            // A start that came to nothing is made again at once, with other choices. Where the driver
            // ends this process first, the library does it.
            if (!shown && appId != 0 && Parts.takeAgain(this, appId)) {
                trial = null
                runOnUiThread { if (!isDestroyed && !cancelled) restart(R.string.retry_other_settings) }
                return@Thread
            }
            // The driver normally ends this process by itself. If it is still here, finish the job.
            Thread.sleep(EXIT_GRACE)
            if (shown) leave() else fail(getString(R.string.ended_early), "exit code $code")
        }, "wine").start()
        if (steamStarts) Thread(::watchSteam, "steam-start").apply { isDaemon = true }.start()
        Thread(::watch, "watch").apply { isDaemon = true }.start()
    }

    /**
     * The library's process holds its screens and pictures, which the game has better use for. Android
     * starts it again, as it was, when the game is over. A download or a voice call lives in it as
     * well, and while one goes on, or the player looks at the library, it stays until later. The
     * service for messages goes with it: the game has its own chat, and the library starts the
     * service again when it is back.
     */
    private val closeLibrary = object : Runnable {
        override fun run() {
            val manager = getSystemService(ActivityManager::class.java)
            @Suppress("DEPRECATION")
            // A game being added stops while one is played, unless the player wants downloads to go on then.
            val keep = if (DownloadQueue.duringGames(this@GameActivity)) LIBRARY_SERVICES + IMPORT_SERVICES else LIBRARY_SERVICES
            val busy = manager.getRunningServices(Int.MAX_VALUE).any { it.service.className in keep }
            if (busy || !visible) {
                // A download that makes way for the game takes a moment to stop.
                root.postDelayed(this, if (shown) CLOSE_LIBRARY_AGAIN else CLOSE_LIBRARY_AFTER)
                return
            }
            if (ChatWatch.running(this@GameActivity)) {
                // Stopped first, or Android would start the library anew for it.
                ChatWatch.stop(this@GameActivity)
                // Messages that come while the game still gets ready are told of by its own chat.
                social?.listen()
                // Or the service would take this end for one that Android made to save battery, and warn of it.
                ChatAlerts.waiting(this@GameActivity, false)
                Report.messagesClosed = true
            }
            manager.runningAppProcesses.orEmpty().filter { it.processName == packageName }.forEach { Process.killProcess(it.pid) }
        }
    }

    private var browser: SteamBrowser? = null

    /** While Steam gets ready there is nothing to see, so the start screen stays. */
    @Volatile private var steamStarts = false

    private fun steamState() = try {
        SteamClient.state(wine).readText().trim()
    } catch (e: IOException) {
        ""
    }

    private fun watchSteam() {
        var said = ""
        while (steamStarts) {
            val state = steamState()
            if (state != said) {
                said = state
                Log.i(TAG, "Steam: $state")
                when (state.substringBefore(' ')) {
                    "starting" -> say(getString(R.string.step_steam_start))
                    "updating" -> say(getString(R.string.step_steam_update, state.substringAfter(' ').toIntOrNull() ?: 0))
                    "signed" -> say(getString(R.string.starting))
                    "asks", "alone" -> {
                        if (state == "asks") SteamSignIn.handAgain(wine)
                        say(getString(R.string.starting))
                        val why = if (state == "asks") R.string.steam_asks else R.string.steam_alone
                        runOnUiThread { if (!isDestroyed && !cancelled) notice(getString(why)) }
                    }
                }
                if (state in setOf("signed", "asks", "alone")) {
                    reached(Stage.GAME)
                    steamStarts = false
                    trial?.begins()
                    // The game's window shows itself; one that does not is not hidden for ever.
                    root.postDelayed(::stillLoading, REVEAL_AFTER)
                    return
                }
            }
            Thread.sleep(500)
        }
    }

    /**
     * Everything that looks at the running game from time to time does so here: one after another, on
     * the slow cores, and seldom once the game has settled. A game that is put away is left alone.
     */
    private fun watch() {
        Process.setThreadPriority(Process.THREAD_PRIORITY_BACKGROUND)
        val began = SystemClock.elapsedRealtime()
        // An installer asks its questions in boxes of its own.
        val messages = if (installing) null else WindowsMessages(wine.log)
        while (true) {
            val seconds = (SystemClock.elapsedRealtime() - began) / 1000
            count()
            LogFile.trim(wine.log)
            messages?.news()?.let { runOnUiThread { showWindowsMessage(it) } }
            if (paused) {
                hang.rest()
                // Android does not say so to a game that it keeps running in the background.
                if (!visible && !rested && Memory.runningOut(this)) runOnUiThread(::rest)
            } else {
                val programs = WinePrograms.alive()
                Report.sample(this, seconds, programs)
                Course.sample(this, seconds, programs, appId)
                Pace.sample(this, seconds)
                presses.news()?.let { Report.pressed(this, it) }
                if (rate.look()) runOnUiThread(::askForRate)
                browser?.look(programs, steamState() == "signed")
                if (!offeredClient && light?.wantsClient == true) {
                    offeredClient = true
                    runOnUiThread(::offerClient)
                }
                if (trial?.sawPicture == true && !steamStarts && took().contains(Own.FAST_SYNC) && hang.look(SystemClock.elapsedRealtime(), programs)) {
                    Parts.hung(this, appId)
                    trial?.hung()
                    trial = null
                    runOnUiThread { offerRestart(R.string.game_hung) }
                }
                trial?.look(SystemClock.elapsedRealtime())
                // What a game draws, and not just any window: that may be one that says why it does not start.
                if (trial?.wantsPicture == true) runOnUiThread { desktop?.let { trial?.lookAt(it) } }
                else if (trial?.sawPicture == true) runOnUiThread(::reveal)
            }
            val settled = seconds > SETTLED_AFTER && browser?.settled != false
            Thread.sleep(if (settled) SELDOM else OFTEN)
        }
    }

    private val hang = Hang()
    private var offeredClient = false

    /** The game asked for what only Valve's client can answer. */
    private fun offerClient() {
        if (isDestroyed || cancelled) return
        val words = if (Memory.little(this)) R.string.needs_full_steam_little else R.string.needs_full_steam
        ask(getString(words), R.string.restart_now) {
            settings.copy(fullSteam = true).save(this, appId)
            restart()
        }
    }

    private fun offerRestart(words: Int) {
        if (isDestroyed || cancelled) return
        ask(getString(words), R.string.restart_now) { restart() }
    }

    /** Ends the game and has the app start it anew. */
    private fun restart(words: Int = R.string.closing) {
        trial?.left()
        trial = null
        calledOff()
        waiting(words)
        Thread {
            wine.stop()
            light?.finish()
            Thread.sleep(EXIT_GRACE)
            runOnUiThread { backToApp(ShellActivity.PLAY) }
        }.start()
    }

    /** From when the time on screen has not been counted yet, or 0 while the game is not on it. */
    private var countedFrom = 0L

    /** Adds the time on screen to what the phone knows of a game whose store knows none. */
    @Synchronized
    private fun count() {
        if (appId >= 0 || installing || !shown) return
        val now = SystemClock.elapsedRealtime()
        val from = countedFrom
        countedFrom = if (visible) now else 0L
        if (from != 0L && now - from >= 1000) PlayLog.add(this, appId, (now - from) / 1000)
        else if (from != 0L && visible) countedFrom = from
    }

    /** Scales the desktop into the screen and tells the input layer where it went. */
    fun fit() {
        val desktop = desktop ?: return
        if (root.width == 0) return
        var scaleX = root.width.toFloat() / desktop.width
        var scaleY = root.height.toFloat() / desktop.height
        if (!settings.stretch) {
            scaleX = minOf(scaleX, scaleY)
            scaleY = scaleX
        }
        val left = (root.width - desktop.width * scaleX) / 2
        val top = (root.height - desktop.height * scaleY) / 2 - raised
        desktop.root.apply {
            if (layoutParams.width != desktop.width || layoutParams.height != desktop.height) {
                layoutParams = FrameLayout.LayoutParams(desktop.width, desktop.height)
            }
            pivotX = 0f
            pivotY = 0f
            this.scaleX = scaleX
            this.scaleY = scaleY
            translationX = left
            translationY = top
        }
        pointer?.setMapping(left, top, scaleX, scaleY)
    }

    override fun desktopReady() {
        WineDriver.wine_config_changed(DPI)
        desktop?.let { WineDriver.wine_desktop_changed(it.width, it.height) }
        // Some programs draw straight on the desktop and never make a window that counts.
        root.postDelayed(::stillLoading, REVEAL_AFTER)
    }

    override fun desktopResized(width: Int, height: Int) = fit()

    override fun programWindowShown() = reveal()

    /**
     * Waited long enough for a window. The screen is not uncovered by itself, as it may still be all
     * black: the player is told, and has the way through for a program that never makes a window.
     */
    private fun stillLoading() {
        if (shown || steamStarts || cancelled || failed) return
        hideProgress()
        say(getString(R.string.game_still_loading))
        status.findViewById<Button>(R.id.start_cancel).run {
            setText(R.string.show_screen)
            setOnClickListener { reveal() }
            visibility = View.VISIBLE
        }
    }

    /** The keyboard is [high] pixels up from the bottom, or gone with 0. */
    private fun keyboard(high: Int) {
        val pointer = pointer ?: return
        // The panel beside the game types for itself and makes its own room.
        val now = if (covered) 0 else high
        if (now == 0 && !typing) return
        typing = now > 0
        showKeyRow(now)
        // Up until where the player last pointed is in the middle of what is left, and no further than the keyboard.
        raised = if (typing) (pointer.cursorAt + raised - (root.height - now - root.px(48)) / 2f).roundToInt().coerceIn(0, now + root.px(48)) else 0
        fit()
        coverControls()
    }

    private var keyRow: KeyRow? = null

    /** The keys that a phone's keyboard lacks, in a row on top of it. */
    private fun showKeyRow(over: Int) {
        if (over == 0) {
            keyRow?.let {
                it.release()
                root.removeView(it)
            }
            keyRow = null
            return
        }
        val row = keyRow ?: KeyRow(this) { action, code, meta ->
            desktop?.takeIf { it.handle != 0 }?.let { WineDriver.wine_keyboard_event(it.handle, action, code, meta) }
        }.also {
            keyRow = it
            root.addView(it, FrameLayout.LayoutParams(-1, root.px(48), Gravity.BOTTOM))
        }
        row.layoutParams = (row.layoutParams as FrameLayout.LayoutParams).apply { bottomMargin = over }
    }

    private fun reveal() {
        if (shown || steamStarts) return
        shown = true
        status.visibility = View.GONE
        windowMark(this).createNewFile()
        // In from the corner, which phones round off, and above the buttons drawn over the game.
        meter = Meter(this) { settings }.also {
            root.addView(it, FrameLayout.LayoutParams(-2, -2))
            it.place(settings.meterCorner)
        }
        if (appId < 0 && !installing) PlayLog.add(this, appId, 0)
        count()
        // Once the game is up, so that connecting takes nothing from its start.
        root.postDelayed({ if (!isFinishing) social?.listen() }, LISTEN_AFTER)
        // Later waits of this screen are no start: nothing to count, and nothing to call off.
        hideProgress()
        // The game gets the memory of the picture shown while it was starting.
        status.findViewById<ImageView>(R.id.start_art).setImageDrawable(null)
        images?.close()
        images = null
    }

    override fun cursorChanged(id: Int, width: Int, height: Int, hotspotX: Int, hotspotY: Int, pixels: IntArray?) {
        pointer?.setCursor(id, width, height, hotspotX, hotspotY, pixels)
    }

    override fun pointerCaptureChanged(capture: Boolean) {
        pointer?.byGame = capture
    }

    override fun rumble(pad: Int, low: Int, high: Int, milliseconds: Int) {
        gamepads?.rumble(pad, low, high, milliseconds)
    }

    val padShown get() = screenPad != null

    val controllerConnected get() = gamepads?.connected == true

    /** Puts what the player has chosen about controls in force. */
    private fun showControls() {
        val desktop = desktop ?: return
        val pointer = pointer ?: return
        screenPad?.let {
            it.release()
            root.removeView(it)
        }
        screenPad = null
        tilt?.stop()
        tilt = null
        pointer.invert = settings.invertCamera
        pointer.relative = settings.relativeMouse
        pointer.trackpad = settings.touch == Touch.TRACKPAD
        pointer.speed = settings.mouseSpeed / 100f
        pointer.arrowWanted = false
        val gamepads = gamepads
        // A controller in the player's hands makes the drawn one only cover the picture, unless the drawn
        // one is for a second player.
        val connected = gamepads?.connected == true
        val wanted = settings.controls != Controls.HIDDEN && (!connected || settings.screenPlayer)
        gamepads?.setScreenPad(wanted && settings.controls == Controls.GAMEPAD)
        val asKeys = settings.controls == Controls.KEYS
        var screenOut: PadOutput? = null
        if (wanted) {
            val out = PadOutput(
                pad = { gamepads?.sendScreenPad(it) },
                // Not at once: a finger is still on the button that opens something over the controls.
                app = { action -> root.post { appAction(action) } },
                key = { action, code -> if (desktop.handle != 0) WineDriver.wine_keyboard_event(desktop.handle, action, code, 0) },
                mouse = pointer,
            )
            screenOut = out
            val pad = ScreenPad(
                this, PadLayout.load(this, appId, asKeys), out, pointer, settings.stickSpeed / 100f, settings.cameraSpeed / 100f,
                presses, settings.stickPlace, settings.deadZone / 100f, settings.buzz,
            ) { gamepads?.tick(it) }
            screenPad = pad
            root.addView(pad, root.indexOfChild(pointer) + 1, FrameLayout.LayoutParams(-1, -1))
        }
        if (settings.tilting != Tilting.OFF) tilt = tiltWith(pointer, screenOut)
        coverControls()
    }

    /** Turning the phone moves the stick of whatever controller the player holds, or else the mouse. */
    private fun tiltWith(pointer: Pointer, screen: PadOutput?): Tilt {
        val pads = gamepads
        val real = pads?.takeIf { it.connected }
        val stick: TiltTarget? = real ?: screen?.takeIf { settings.controls == Controls.GAMEPAD }
        val target = if (settings.gyroMoves == GyroMoves.MOUSE) null else stick
        val button = Press.of(settings.tiltButton)
        val aiming = {
            fun holds(press: Press) = screen?.holds(press) == true || pads?.holds(press) == true
            if (button != null) holds(button) else holds(Press.of("LT")!!) || pointer.aiming
        }
        return Tilt(this, settings.tilting, settings.tiltSpeed / 100f, aiming, target, pointer)
    }

    /** A button on the screen that is for the app. */
    private fun appAction(action: Int) {
        if (covered) return
        when (action) {
            Press.APP_SCREENSHOT -> takeScreenshot()
            Press.APP_KEYBOARD -> showKeyboard()
            Press.APP_MENU -> openMenu()
            Press.APP_PAUSE -> {
                // As when the game is come back to: it stands until the menu is closed.
                if (desktop == null || !shown) return
                pause()
                openMenu()
                waitsForPlayer = true
            }
        }
    }

    /** The drawn buttons would only show from behind the menu, and nothing on them stays held. */
    private fun coverControls() {
        screenPad?.let {
            // They would lie over the keyboard, or over what is typed into.
            val away = covered || typing
            if (away) it.release()
            it.visibility = if (away) View.INVISIBLE else View.VISIBLE
        }
        if (visible && !covered) tilt?.start() else tilt?.stop()
        if (covered) {
            // What was held is let go of, and a mouse the game had taken is the player's again.
            gamepads?.release()
            pointer?.fingersCancelled()
            pointer?.releasePointerCapture()
        } else {
            takeMovesAtOnce()
            takeMouse()
        }
        if (waitsForPlayer && visible && !covered) {
            waitsForPlayer = false
            resumeGame()
        }
    }

    /** Whether something is over the game that has all that is pressed. */
    private val covered get() = menu != null || editor != null || social?.covering == true

    /** The panel or the call's screen has come or gone. */
    fun cover() {
        coverControls()
        asks.covered(panelOpen)
    }

    private fun takeMouse() {
        val pointer = pointer?.takeIf { it.captured } ?: return
        pointer.requestFocus()
        pointer.requestPointerCapture()
    }

    private fun addMenuButton() {
        val button = ImageButton(this).apply {
            setImageResource(R.drawable.ic_game_menu)
            imageTintList = ColorStateList.valueOf(0xCCFFFFFF.toInt())
            setBackgroundResource(R.drawable.bg_menu_button)
            scaleType = ImageView.ScaleType.FIT_CENTER
            setPadding(px(13), px(13), px(13), px(13))
            // A gamepad's presses belong to the game.
            isFocusable = false
            contentDescription = getString(R.string.game_menu)
            setOnClickListener { openMenu() }
        }
        root.addView(button, FrameLayout.LayoutParams(root.px(48), root.px(48), Gravity.TOP or Gravity.START))
        Carried.place(button)
    }

    private fun openMenu() {
        if (desktop == null || covered) return
        val opened = GameMenu(this, root, social ?: return)
        menu = opened
        root.addView(opened.view)
        opened.focus()
        coverControls()
    }

    fun closeMenu() {
        val opened = menu ?: return
        menu = null
        root.removeView(opened.view)
        coverControls()
    }

    /** The button of the phone, or the middle ones of a controller: out of what is open, or into the menu. */
    private fun goBack() {
        val menu = menu
        val editor = editor
        when {
            failed -> leave()
            editor != null -> editor.close()
            menu != null -> menu.back()
            social?.covering == true -> social?.back()
            // Nothing runs yet that a menu could be over. Asked first: a swipe for back comes easily.
            desktop == null && !cancelled -> askToCancel()
            else -> openMenu()
        }
    }

    /** Its own words for both answers: next to "Cancel", a button that stops the start would be taken for it. */
    private fun askToCancel() {
        AlertDialog.Builder(this)
            .setMessage(R.string.cancel_start_question)
            .setPositiveButton(R.string.call_off_start) { _, _ -> cancelStart() }
            .setNegativeButton(R.string.keep_starting, null)
            .showFullscreen(AlertDialog.BUTTON_POSITIVE)
    }

    /** Lets the player move the buttons, over the game as it goes on. */
    fun editControls() {
        closeMenu()
        val opened = PadEditor(this, appId, settings.controls == Controls.KEYS) {
            editor?.let(root::removeView)
            editor = null
            showControls()
        }
        editor = opened
        root.addView(opened, FrameLayout.LayoutParams(-1, -1))
        coverControls()
    }

    fun takeScreenshot() {
        if (!visible) return
        // The picture of a game that was stopped is empty until it has drawn again.
        val early = pictureFrom - SystemClock.elapsedRealtime()
        if (early <= 0) Screenshot.take(this, title(), desktop)
        else root.postDelayed(::takeScreenshot, minOf(early, FIRST_PICTURE))
    }

    fun sendReport(note: String = "") = Report.send(this, title(), note)

    fun change(next: GameSettings) {
        val resized = next.screen != settings.screen
        val moved = next.fastCores != settings.fastCores
        settings = next
        next.save(this, appId)
        gamepads?.set(next)
        showControls()
        meter?.place(next.meterCorner)
        meter?.show()
        if (resized) resize()
        if (moved) moveToCores(next.fastCores)
        // What is not said here is as it was at the start.
        val skip = next.textures.skipped ?: if (Memory.little(this)) "1" else "0"
        val small = next.saveMemory && next.smallTextures
        writeLive("fps=${frames(next.frameLimit)}\nskip=$skip\nsmall=${if (small) 1 else 0}\nqueue=${if (next.shortQueue) 1 else 0}\nvolume=${next.volume}\n${microphone(next)}")
        dim()
        // The screen follows only a limit that the game now has.
        if (frameLimitsNow(next.frameLimit)) {
            rate.limit = next.frameLimit
            if (desktop != null) askForRate()
        }
    }

    /** The screen's own light while the game is on it. */
    private fun dim() {
        window.attributes = window.attributes.also {
            it.screenBrightness = if (settings.brightness > 0) settings.brightness / 100f else -1f
        }
    }

    private val liveFile by lazy { File(filesDir, "wine/live-$appId") }

    /** Made by our Direct3D once it has drawn a few seconds of the game. */
    private val drawnMark by lazy { File(liveFile.path + ".drawn") }

    /** Made by Wine's driver once a game has drawn a while with it, where it takes changes of the live file. */
    private val driverMark by lazy { File(liveFile.path + ".driver") }

    /** What Wine's driver holds the game to until it is started anew, null for nothing. Settled once a start. */
    private val driverLimit by lazy {
        val drew = drawnMark.exists()
        drawnMark.delete()
        if (drew) null else settings.frameLimit
    }

    private fun frames(limit: FrameLimit) = limit.value?.toIntOrNull() ?: 0

    private fun writeLive(text: String) {
        try {
            liveFile.parentFile?.mkdirs()
            liveFile.writeText(text)
        } catch (e: IOException) {
            Log.w(TAG, "could not write what changes while the game runs", e)
        }
    }

    /**
     * Whether short queue and texture settings arrive in the running game: only our Direct3D takes them,
     * and until it has drawn a few seconds they are taken to wait for the next start.
     */
    fun liveNow(): Boolean = drawnMark.exists()

    /** Whether the running game is held to [next] at once. */
    fun frameLimitsNow(next: FrameLimit): Boolean {
        if (driverMark.exists()) return true
        val held = driverLimit?.let(::frames) ?: 0
        return liveNow() && (held == 0 || frames(next) in 1..held)
    }

    /** Puts the running programs on the fast cores, or lets them use all again. Windows still counts them as before. */
    private fun moveToCores(fast: Boolean) {
        val all = (0 until Runtime.getRuntime().availableProcessors()).toList()
        val cores = if (fast) fastest() ?: return else all
        val mask = cores.fold(0L) { mask, core -> mask or (1L shl core) }.toString(16)
        Thread({
            for (program in WinePrograms.alive()) {
                try {
                    ProcessBuilder("/system/bin/taskset", "-a", "-p", mask, program.pid.toString()).start().waitFor()
                } catch (e: IOException) {
                    Log.w(TAG, "could not move ${program.pid} to other cores", e)
                }
            }
        }, "cores").start()
    }

    /** Whether another resolution shows without the game being started anew. */
    val resizes get() = shown && !installing && ::wine.isInitialized && wine.resizes

    private val resizing = Any()

    /** Gives the running desktop the size now chosen; what is drawn and touched follows [desktopResized]. */
    private fun resize() {
        if (!resizes) return
        Thread({
            // One after another, so that the last choice is the one that stays.
            synchronized(resizing) {
                val (width, height) = desktopSize()
                try {
                    if (!wine.resize(width, height)) Log.w(TAG, "the desktop did not take ${width}x$height")
                } catch (e: IOException) {
                    Log.w(TAG, "could not change the size of the desktop", e)
                }
            }
        }, "resize").start()
    }

    /** Over to the app, with the game waiting where it is, to be come back to. */
    fun minimise() {
        // It stays stopped on the way out.
        waitsForPlayer = false
        closeMenu()
        root.removeCallbacks(closeLibrary)
        startActivity(Intent(this, ShellActivity::class.java).addFlags(Intent.FLAG_ACTIVITY_REORDER_TO_FRONT))
    }

    fun showKeyboard() {
        val pointer = pointer ?: return
        pointer.softKeyboard = true
        // Only so is this window told how high the keyboard stands, to move the game out from under it.
        window.setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_ADJUST_RESIZE)
        pointer.requestFocus()
        val input = getSystemService(InputMethodManager::class.java)
        input.restartInput(pointer)
        input.showSoftInput(pointer, 0)
    }

    fun quit() {
        root.removeCallbacks(closeLibrary)
        // What was put away is not worth bringing back for a game that ends.
        putAway = null
        calledOff()
        // Only programs that run can be asked to end.
        waitsForPlayer = false
        resumeGame()
        closeMenu()
        lastRun(this).delete()
        trial?.left()
        trial = null
        waiting(R.string.closing)
        Thread {
            wine.stop()
            light?.finish()
            Thread.sleep(EXIT_GRACE)
            leave()
        }.start()
    }

    /** [programs] is false where the Windows programs running are not this game's. */
    private fun leave(programs: Boolean = true) {
        runOnUiThread {
            root.removeCallbacks(closeLibrary)
            stopService(Intent(this, GameService::class.java))
            if (programs) WinePrograms.signal(OsConstants.SIGKILL)
            finish()
            root.postDelayed({ Process.killProcess(Process.myPid()) }, 300)
        }
    }

    /** Says in the player's words what went wrong and what to do; what was thrown is among the details. */
    private fun fail(thrown: Throwable) {
        val causes = generateSequence(thrown) { it.cause }.toList()
        val words = when {
            thrown is Explained -> thrown.message.orEmpty()
            causes.any { "ENOSPC" in it.message.orEmpty() } || filesDir.usableSpace < LEAST_ROOM -> getString(R.string.failed_space)
            causes.any { it is UnknownHostException || it is SocketException || it is SocketTimeoutException || it is SSLException } ->
                getString(R.string.failed_network)
            else -> getString(R.string.failed_other)
        }
        fail(words, causes.joinToString("\ncaused by ") { it.toString() })
    }

    private fun fail(why: String, raw: String) = runOnUiThread {
        // A start that was called off fails as it is torn down, which is nothing to tell.
        if (cancelled) return@runOnUiThread
        failed = true
        calledOff()
        val log = if (::wine.isInitialized && wine.log.isFile) Secrets.hide(LogFile.end(wine.log)).takeLast(3000) else ""
        Log.e(TAG, "failed: $raw\n$log")
        // This screen says what happened, so the library does not have to.
        lastRun(this).delete()
        tilt?.stop()
        tilt = null
        social?.close()
        social = null
        // Nothing listens here any more, and the library may be gone.
        ChatWatch.start(this)
        root.removeAllViews()
        menu = null
        editor = null
        screenPad = null
        desktop = null
        val view = layoutInflater.inflate(R.layout.game_failed, root, false)
        view.findViewById<TextView>(R.id.failed_why).text = why
        // Where the words send the player to the launch settings, that button leads and the report follows.
        val adjust = appId != 0 && (why == getString(R.string.no_program) || why == getString(R.string.ended_early))
        val send = view.findViewById<View>(if (adjust) R.id.failed_send_second else R.id.failed_send)
        val settings = view.findViewById<View>(if (adjust) R.id.failed_settings_first else R.id.failed_settings)
        if (adjust) {
            for (id in listOf(R.id.failed_send, R.id.failed_settings)) view.findViewById<View>(id).visibility = View.GONE
        }
        send.visibility = View.VISIBLE
        send.setOnClickListener { sendReport("$why ($raw)") }
        view.findViewById<View>(R.id.failed_close).setOnClickListener { leave() }
        // Steam's own window is no game of the library's, with a page and settings of its own.
        view.findViewById<View>(R.id.failed_again).run {
            visibility = if (appId != 0) View.VISIBLE else View.GONE
            setOnClickListener { backToApp(ShellActivity.PLAY) }
        }
        settings.run {
            visibility = if (appId != 0) View.VISIBLE else View.GONE
            setOnClickListener { backToApp(ShellActivity.OPTIONS) }
        }
        view.findViewById<View>(R.id.failed_details).apply {
            setOnClickListener {
                val details = view.findViewById<TextView>(R.id.failed_log)
                val open = details.visibility != View.VISIBLE
                details.text = "$raw\n\n$log".trim()
                details.visibility = if (open) View.VISIBLE else View.GONE
                (this as Button).setText(if (open) R.string.hide_details else R.string.details)
            }
        }
        root.addView(view)
        (if (adjust) settings else send).requestFocus()
    }

    /**
     * Ends this process and has the app do [action] with the game. Only a new process can start it
     * again: Wine's driver starts once in one.
     */
    private fun backToApp(action: String) {
        startActivity(
            Intent(this, ShellActivity::class.java).setAction(action)
                .putExtra(ShellActivity.EXTRA_GAME, appId)
                .addFlags(Intent.FLAG_ACTIVITY_REORDER_TO_FRONT or Intent.FLAG_ACTIVITY_SINGLE_TOP),
        )
        leave()
    }

    override fun dispatchTouchEvent(event: MotionEvent): Boolean {
        Pace.touched(event)
        if (event.actionMasked == MotionEvent.ACTION_DOWN) hang.pressed()
        return super.dispatchTouchEvent(event)
    }

    private var chordHeld = false
    private val chordMenu = Runnable {
        chordHeld = false
        openMenu()
    }

    override fun dispatchKeyEvent(event: KeyEvent): Boolean {
        if (event.action == KeyEvent.ACTION_DOWN && event.repeatCount == 0) hang.pressed()
        // With the start failed the controller presses the buttons of the screen that says so.
        if (covered || failed) return super.dispatchKeyEvent(event)
        if (gamepads?.key(event) == true) {
            // The Guide button opens the menu, for playing without touching the screen. So do Back and
            // Start held together, for a controller that has no Guide.
            if (event.keyCode == KeyEvent.KEYCODE_BUTTON_MODE && event.action == KeyEvent.ACTION_UP && settings.menuButton.guide) openMenu()
            val chord = gamepads?.menuChord(event.deviceId) == true
            if (chord != chordHeld) {
                chordHeld = chord
                root.removeCallbacks(chordMenu)
                if (chord) root.postDelayed(chordMenu, CHORD_HOLD)
            }
            return true
        }
        val desktop = desktop
        if (desktop == null || desktop.handle == 0 || event.keyCode in SYSTEM_KEYS) return super.dispatchKeyEvent(event)
        return WineDriver.wine_keyboard_event(desktop.handle, event.action, event.keyCode, event.metaState) ||
            super.dispatchKeyEvent(event)
    }

    override fun dispatchGenericMotionEvent(event: MotionEvent): Boolean =
        (!covered && !failed && gamepads?.motion(event) == true) || super.dispatchGenericMotionEvent(event)

    @Deprecated("Only called below Android 13")
    override fun onBackPressed() = goBack()

    override fun onWindowFocusChanged(hasFocus: Boolean) {
        super.onWindowFocusChanged(hasFocus)
        if (hasFocus) {
            goFullscreen(underCamera = true)
            if (!covered && pointer?.captured == true) pointer?.requestPointerCapture()
            takeMovesAtOnce()
        }
    }

    /**
     * Android keeps moves back until the next picture of the screen, up to 16 ms, to hand them over
     * together. The game draws by a clock of its own and is to have each at once. This is asked for
     * again whenever something else had the focus, which ends it.
     */
    private fun takeMovesAtOnce() = window.decorView.requestUnbufferedDispatch(
        InputDevice.SOURCE_CLASS_POINTER or InputDevice.SOURCE_CLASS_JOYSTICK or
            InputDevice.SOURCE_CLASS_TRACKBALL or InputDevice.SOURCE_CLASS_POSITION,
    )

    override fun onStart() {
        Flight.away = false
        super.onStart()
        root.removeCallbacks(leftSpeaking)
        visible = true
        count()
        val returned = paused && shown
        trial?.back()
        // A game that is come back to waits in the menu. One that was putting its memory away stops at once.
        if (returned) freeze.run() else resumeGame()
        // A controller may have been plugged in or taken away meanwhile.
        showControls()
        social?.shown()
        if (returned) {
            openMenu()
            waitsForPlayer = true
            // Goes on at once if nothing could be put over it.
            coverControls()
        }
        // The app may have been looked at meanwhile: its memory is taken back for the game.
        if (shown || wasAway) {
            root.removeCallbacks(closeLibrary)
            root.postDelayed(closeLibrary, CLOSE_LIBRARY_AFTER)
        }
    }

    override fun onNewIntent(intent: Intent) {
        super.onNewIntent(intent)
        social?.take(intent)
        if (visible) social?.shown()
        // Test builds can have the resolution changed from outside, as the menu does it.
        if (debuggable) intent.getStringExtra(EXTRA_SCREEN)?.let { name ->
            Screen.entries.firstOrNull { it.name == name }?.let { change(settings.copy(screen = it)) }
        }
        // Posted, so that the game is on view before it is ended.
        if (intent.getBooleanExtra(ShellActivity.EXTRA_QUIT, false)) root.post {
            if (desktop == null) cancelStart() else quit()
        }
    }

    /** A photo chosen for a friend, or what is to go with a report. */
    override fun onActivityResult(requestCode: Int, resultCode: Int, data: Intent?) {
        social?.picked(requestCode, resultCode, data)
        ReportDialog.picked(this, requestCode, resultCode, data)
    }

    override fun onRequestPermissionsResult(requestCode: Int, permissions: Array<String>, grantResults: IntArray) {
        if (requestCode == MICROPHONE_FOR_GAME) microphoneAsked?.countDown()
        social?.permitted(requestCode, grantResults)
    }

    /** A game nobody is looking at is stopped where it is, so it neither plays sound nor drains the battery. */
    override fun onStop() {
        Flight.away = true
        visible = false
        wasAway = true
        count()
        // The system's window for speaking is part of the game: it stands over it for a few words.
        val speaking = social?.speaking == true
        social?.hidden()
        screenPad?.release()
        tilt?.stop()
        gamepads?.quiet()
        root.removeCallbacks(chordMenu)
        chordHeld = false
        editor?.save()
        if (speaking) root.postDelayed(leftSpeaking, LONGEST_SPEAKING) else leaveStopped()
        super.onStop()
    }

    private fun leaveStopped() {
        if (desktop != null && !isFinishing) {
            trial?.left()
            pause()
        }
    }

    /** Whoever left the phone from that window has left the game too. */
    private val leftSpeaking = Runnable { if (!visible) leaveStopped() }

    private fun pause() {
        waitsForPlayer = false
        // One that still waited has its memory where it was put.
        if (!paused) {
            paused = true
            rested = false
        }
        freeze.run()
    }

    /**
     * Gives up a waiting game's memory. Until Android runs short of it the game keeps everything where
     * it is, and going back to it takes no time at all.
     */
    private fun rest() {
        if (!paused || rested || visible) return
        rested = true
        val stays = browser?.paused.orEmpty()
        thread(name = "rest") {
            val memory = PutAway.of(WinePrograms.alive().map { it.pid } - stays)
            runOnUiThread {
                if (!paused || visible) return@runOnUiThread
                putAway = memory
                putToRest()
            }
        }
    }

    private fun putToRest() {
        // Steam's browser stays stopped and cannot answer.
        val before = Savings.rests(this) - browser?.paused.orEmpty()
        WinePrograms.rest()
        // They have to be running to put their memory away, so they are stopped again only after that.
        WinePrograms.signal(OsConstants.SIGCONT, browser?.paused.orEmpty())
        val latest = SystemClock.elapsedRealtime() + LONGEST_REST
        val whenDone = object : Runnable {
            override fun run() {
                if (!paused) return
                if (Savings.rested(applicationContext, before) || SystemClock.elapsedRealtime() > latest) freeze.run()
                else root.postDelayed(this, 500)
            }
        }
        root.postDelayed(whenDone, REST_TIME)
    }

    override fun onTrimMemory(level: Int) {
        super.onTrimMemory(level)
        // The levels between these two only say that the game is out of sight.
        if (level == TRIM_MEMORY_RUNNING_CRITICAL || level >= TRIM_MEMORY_BACKGROUND) rest()
    }

    private val freeze = Runnable { WinePrograms.signal(OsConstants.SIGSTOP) }

    private fun resumeGame() {
        if (!paused) return
        paused = false
        pictureFrom = Long.MAX_VALUE
        root.removeCallbacks(freeze)
        val memory = putAway ?: return goOn()
        putAway = null
        say(getString(R.string.step_return))
        status.visibility = View.VISIBLE
        thread(name = "return") {
            val began = SystemClock.elapsedRealtime()
            val bytes = memory.bringBack(LONGEST_RETURN)
            Log.i(TAG, "${bytes shr 20} MB came back in ${SystemClock.elapsedRealtime() - began} ms")
            runOnUiThread {
                if (!paused) goOn()
            }
        }
    }

    private fun goOn() {
        // Steam's browser stays stopped, or it would grow again.
        WinePrograms.signal(OsConstants.SIGCONT, browser?.paused.orEmpty())
        pictureFrom = SystemClock.elapsedRealtime() + FIRST_PICTURE
        if (shown) status.visibility = View.GONE
    }

    private fun askForSound() {
        val request = AudioFocusRequest.Builder(AudioManager.AUDIOFOCUS_GAIN)
            .setAudioAttributes(AudioAttributes.Builder().setUsage(AudioAttributes.USAGE_GAME).build())
            .build()
        audio = request
        getSystemService(AudioManager::class.java).requestAudioFocus(request)
    }

    override fun onDestroy() {
        social?.close()
        audio?.let { getSystemService(AudioManager::class.java).abandonAudioFocusRequest(it) }
        super.onDestroy()
    }

    /** Splits a command line at spaces that are not inside quotes. */
    private fun split(line: String): List<String> =
        Regex("\"([^\"]*)\"|(\\S+)").findAll(line).map { it.groups[1]?.value ?: it.value }.toList()

    companion object {
        private const val TAG = "Deviant"

        /** Whether this process has a game. */
        private var started = false
        private const val EXTRA_APP = "app"
        private const val EXTRA_TITLE = "title"
        private const val EXTRA_ART = "art"
        private const val EXTRA_STEAM = "steam"
        private const val EXTRA_SIGN_IN = "signin"
        private const val EXTRA_LAUNCH = "launch"
        private const val EXTRA_PROGRAM = "program"
        private const val EXTRA_VARIABLES = "variables"
        private const val EXTRA_LOOK = "look"
        private const val EXTRA_SCREEN = "screen"
        private const val EXTRA_JOIN = "join"
        private const val EXTRA_OFFLINE = "offline"
        private const val EXTRA_INSTALL = "install"
        private const val EXTRA_INSTALL_ARGUMENTS = "install_arguments"
        private const val MSIEXEC = "C:\\windows\\system32\\msiexec.exe"
        private const val MICROPHONE_FOR_GAME = 10
        private const val MICROPHONE_WAIT = 30L
        private const val LONGEST_SPEAKING = 60_000L
        private const val INSTALL_LINES = 600

        /** Memory seen by other threads in any order. */
        private val FAST_TRANSLATION = mapOf("GAMEDECK_CPU_STRICT" to "0")

        private const val DPI = 96
        private const val FEW_CORES = 4
        private const val START = "C:\\windows\\system32\\start.exe"
        private const val OFTEN = 3_000L
        private const val SELDOM = 10_000L
        private const val SETTLED_AFTER = 30L
        private const val CLOSE_LIBRARY_AT_START = 3_000L
        private const val CLOSE_LIBRARY_AFTER = 10_000L
        private const val CLOSE_LIBRARY_AGAIN = 60_000L
        private const val LISTEN_AFTER = 5_000L
        private val LIBRARY_SERVICES = setOf(DownloadService::class.java.name, Voice::class.java.name)
        private val IMPORT_SERVICES = setOf(ImportService::class.java.name, ImportTransfer::class.java.name)
        private const val REST_TIME = 2_000L
        private const val LONGEST_REST = 20_000L
        private const val LONGEST_RETURN = 4_000L
        private const val FIRST_PICTURE = 1_000L
        private const val REVEAL_AFTER = 20_000L
        private const val CHORD_HOLD = 800L
        private const val EXIT_GRACE = 4_000L
        /** With less than this left on the phone a failed start is put down to that. */
        private const val LEAST_ROOM = 200L shl 20
        private val SYSTEM_KEYS = setOf(
            KeyEvent.KEYCODE_BACK, KeyEvent.KEYCODE_VOLUME_UP, KeyEvent.KEYCODE_VOLUME_DOWN, KeyEvent.KEYCODE_VOLUME_MUTE,
        )

        private fun intent(context: Context, title: String) = Intent(context, GameActivity::class.java)
            .putExtra(EXTRA_TITLE, title)
            .putExtra(EXTRA_LAUNCH, System.currentTimeMillis())

        /** Holds the number and name of the game that runs, until the player ends it. */
        fun lastRun(context: Context) = File(context.filesDir, "last-run")

        private fun windowMark(context: Context) = File(context.filesDir, "last-run-window")

        /**
         * Whether the last game's process went because something broke, and not because the player
         * left it from inside the game. To be asked before [lastRun] is deleted.
         */
        fun endedBadly(context: Context): Boolean {
            // One of which nothing was ever seen has not been played.
            if (!windowMark(context).isFile) return true
            // Nothing else is left of a phone that went off in a game.
            if (Flight.cutOff(context)) return true
            val began = lastRun(context).lastModified()
            val end = context.getSystemService(ActivityManager::class.java).getHistoricalProcessExitReasons(null, 0, 16)
                .firstOrNull { it.processName.endsWith(":game") && it.timestamp >= began }
            if (end != null) {
                val asked = end.reason == ApplicationExitInfo.REASON_USER_REQUESTED || end.reason == ApplicationExitInfo.REASON_USER_STOPPED
                if (asked) return false
                if (end.reason != ApplicationExitInfo.REASON_EXIT_SELF || end.status != 0) return true
            }
            // Wine's driver ends the process the same way after a crash: only its log tells them apart.
            return Parts.broke(File(context.filesDir, "wine/wine.log"))
        }

        /** Whether Android ended the last game's process to get memory. To be asked before [lastRun] is deleted. */
        fun outOfMemory(context: Context): Boolean {
            val began = lastRun(context).lastModified()
            return context.getSystemService(ActivityManager::class.java).getHistoricalProcessExitReasons(null, 0, 16)
                .firstOrNull { it.processName.endsWith(":game") && it.timestamp >= began }?.reason == ApplicationExitInfo.REASON_LOW_MEMORY
        }

        /** True while the game's process is alive, as when the player has only switched away from it. */
        fun running(context: Context) = context.getSystemService(android.app.ActivityManager::class.java)
            .runningAppProcesses.orEmpty().any { it.processName.endsWith(":game") }

        /** [join] is what the game is also started with to get into a friend's. */
        fun play(context: Context, game: Game, join: String = "", offline: Boolean = false) = context.startActivity(
            intent(context, game.name).putExtra(EXTRA_APP, game.appId).putExtra(EXTRA_ART, Images.splashAddress(game))
                .putExtra(EXTRA_JOIN, join).putExtra(EXTRA_OFFLINE, offline),
        )

        /** Runs the installer of the game that is being added. */
        fun install(context: Context, title: String, installer: File) = context.startActivity(
            intent(context, title).putExtra(EXTRA_APP, OwnRules.PENDING).putExtra(EXTRA_INSTALL, installer.path),
        )

        fun openSteam(context: Context) =
            context.startActivity(intent(context, "Steam").putExtra(EXTRA_STEAM, true))
    }
}
