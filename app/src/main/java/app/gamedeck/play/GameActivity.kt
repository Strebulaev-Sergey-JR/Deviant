package app.gamedeck.play

import android.app.Activity
import android.content.Context
import android.content.Intent
import android.content.pm.ApplicationInfo
import android.graphics.Color
import android.media.AudioAttributes
import android.media.AudioFocusRequest
import android.media.AudioManager
import android.net.ConnectivityManager
import android.os.Build
import android.os.Bundle
import android.os.Process
import android.system.ErrnoException
import android.system.Os
import android.system.OsConstants
import android.util.Log
import android.view.Display
import android.view.Gravity
import android.view.KeyEvent
import android.view.MotionEvent
import android.view.View
import android.view.WindowManager
import android.view.inputmethod.InputMethodManager
import android.widget.Button
import android.widget.FrameLayout
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.TextView
import android.window.OnBackInvokedDispatcher
import app.amphora.sdk.internal.driver.WineDriver
import app.gamedeck.Games
import app.gamedeck.Memory
import app.gamedeck.Phone
import app.gamedeck.R
import app.gamedeck.DownloadService
import android.app.ActivityManager
import app.gamedeck.Session
import app.gamedeck.WindowsRuntime
import app.gamedeck.Wine
import app.gamedeck.goFullscreen
import java.io.File
import java.io.IOException
import kotlin.math.roundToInt

/**
 * A running game. It has a process of its own (see the manifest): Wine's display driver can start
 * only once in a process and ends the process when the game's desktop closes.
 */
class GameActivity : Activity(), Desktop.Events {
    private lateinit var root: FrameLayout
    private lateinit var status: TextView
    private lateinit var wine: Wine
    private lateinit var settings: GameSettings
    private var appId = 0
    private var desktop: Desktop? = null
    private var pointer: Pointer? = null
    private var screenPad: ScreenPad? = null
    private var gamepads: Gamepads? = null
    private var menu: View? = null
    private var shown = false
    @Volatile private var paused = false
    @Volatile private var rested = false
    private var visible = false
    private var audio: AudioFocusRequest? = null

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        // Android brings this screen back when the game's process ends. That must not start it again.
        val launch = intent.getLongExtra(EXTRA_LAUNCH, 0)
        val marker = File(cacheDir, "last-launch")
        if (savedInstanceState != null || (marker.isFile && marker.readText() == launch.toString())) {
            finish()
            Process.killProcess(Process.myPid())
            return
        }
        marker.writeText(launch.toString())
        // Read by the library if this process ends without the player having asked.
        lastRun(this).writeText(title())

        appId = intent.getIntExtra(EXTRA_APP, 0)
        settings = GameSettings.load(this, appId)
        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        root = FrameLayout(this).apply { setBackgroundColor(Color.BLACK) }
        status = TextView(this).apply {
            setTextColor(Color.WHITE)
            textSize = 16f
            gravity = Gravity.CENTER
            setPadding(48, 48, 48, 48)
        }
        root.addView(status, FrameLayout.LayoutParams(-1, -1))
        setContentView(root)
        goFullscreen(underCamera = true)
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
            onBackInvokedDispatcher.registerOnBackInvokedCallback(OnBackInvokedDispatcher.PRIORITY_DEFAULT) { toggleMenu() }
        }
        startForegroundService(Intent(this, GameService::class.java).putExtra(GameService.EXTRA_TITLE, title()))
        Thread(::prepare, "prepare").start()
    }

    private fun title() = intent.getStringExtra(EXTRA_TITLE) ?: getString(R.string.app_name)

    private fun say(text: String) = runOnUiThread {
        status.text = text
        Log.i(TAG, text)
    }

    /** Everything slow that has to be there before the game's desktop can start. */
    private fun prepare() {
        try {
            say(getString(R.string.starting, title()))
            WindowsRuntime.install(this, ::say)
            wine = Wine(this, variables(), ownDirect3D = settings.direct3d == Direct3D.OWN)
            // Whatever an earlier game left running would hold on to the old desktop.
            wine.stop()
            say(getString(R.string.preparing_windows))
            wine.prepare()
            writeNameServers()
            val command = command()
            runOnUiThread { if (!isDestroyed) start(command.first, command.second) }
        } catch (e: Exception) {
            Log.e(TAG, "could not start", e)
            fail(e.message ?: e.toString())
        }
    }

    private val debuggable get() = applicationInfo.flags and ApplicationInfo.FLAG_DEBUGGABLE != 0

    private fun variables(): Map<String, String> {
        val variables = HashMap<String, String>()
        variables["WINE_ANDROID_SOCKET"] = "gamedeck-${Process.myPid()}"
        variables["WINE_ANDROID_RESOLV_CONF"] = File(filesDir, "wine/resolv.conf").path
        if (!settings.fastSync) variables["WINEFSYNC"] = "0"
        if (settings.fastCores) fastCores()?.let { variables["WINE_CPU_TOPOLOGY"] = it }
        if (settings.fastTranslation && !settings.steam) variables["FEX_TSOENABLED"] = "0"
        if (settings.shortQueue) {
            val file = File(filesDir, "dxvk.conf")
            file.writeText("dxgi.maxFrameLatency = 1\nd3d9.maxFrameLatency = 1\n")
            variables["DXVK_CONFIG_FILE"] = Wine.windowsPath(file)
            variables["GAMEDECK_SHORT_QUEUE"] = "1"
        }
        settings.textures.skipped?.let { variables["GAMEDECK_TEXTURE_SKIP"] = it }
        settings.frameLimit.value?.let { variables["WINE_ANDROID_FRAME_RATE"] = it }
        if (settings.showFps) {
            variables["DXVK_HUD"] = "fps,memory"
            variables["GAMEDECK_SHOW_RATE"] = "1"
        }
        if (appId > 0) {
            // What Steam itself sets for a game it starts.
            variables["SteamAppId"] = appId.toString()
            variables["SteamGameId"] = appId.toString()
        }
        // Test builds can be told more from outside, such as which graphics driver to use.
        if (debuggable) {
            intent.getStringExtra(EXTRA_VARIABLES)?.split(';')?.filter { '=' in it }?.forEach {
                variables[it.substringBefore('=')] = it.substringAfter('=')
            }
        }
        return variables
    }

    /** What to run, and the folder to run it in. */
    private fun command(): Pair<List<String>, File> {
        if (debuggable) {
            intent.getStringExtra(EXTRA_PROGRAM)?.let { return it.split('|') to wine.prefix }
        }
        if (intent.getBooleanExtra(EXTRA_STEAM, false)) {
            SteamClient.install(wine, cacheDir, ::say)
            signIn()
            return SteamClient.open() to wine.prefix
        }
        val start = Programs.choose(this, appId, settings) ?: throw IOException(getString(R.string.no_program))
        val useSteam = settings.steam && SteamClient.wanted(Games.folder(this, appId))
        if (useSteam) {
            SteamClient.install(wine, cacheDir, ::say)
            signIn()
            browser = SteamBrowser(start.program.name, appId) { Memory.little(this) || Memory.runningOut(this) }
            return SteamClient.play(this, wine, start.program, gameVariables(), start.arguments, start.folder) to start.folder
        }
        return listOf(Wine.windowsPath(start.program)) + split(start.arguments) to start.folder
    }

    /** Gives the client the sign-in made in the app. Without that it still asks for one itself. */
    private fun signIn() {
        say(getString(R.string.signing_in_steam))
        // Test builds can be told whom to sign in, having nobody signed in to the app.
        val given = if (!debuggable) null else intent.getStringExtra(EXTRA_SIGN_IN)?.split(':')
            ?.let { (account, steamId, token) -> Session(account, steamId, token) }
        try {
            SteamSignIn.hand(this, wine, given)
        } catch (e: Exception) {
            Log.e(TAG, "could not sign Steam in", e)
        }
    }

    /** Settings for the game's own process only: Steam beside it keeps the careful ones. */
    private fun gameVariables(): Map<String, String> =
        if (settings.fastTranslation) mapOf("FEX_TSOENABLED" to "0") else emptyMap()

    /** The fastest cores, as Wine wants them listed, or null where all are alike. */
    private fun fastCores(): String? {
        val speeds = (0 until Runtime.getRuntime().availableProcessors()).map { core ->
            try {
                File("/sys/devices/system/cpu/cpu$core/cpufreq/cpuinfo_max_freq").readText().trim().toLong()
            } catch (e: Exception) {
                return null
            }
        }
        val slowest = speeds.minOrNull() ?: return null
        val fast = speeds.indices.filter { speeds[it] > slowest }
        return if (fast.size < 2) null else "${fast.size}:${fast.joinToString(",")}"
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
        val lines = when (settings.screen) {
            // Older graphics chips draw fewer points in time.
            Screen.AUTO -> if (Phone.olderTranslator(this)) 540 else 720
            Screen.LOW -> 540
            Screen.HIGH -> 1080
            Screen.NATIVE -> height
            Screen.CLASSIC -> return 800 to 600
        }.coerceAtMost(height)
        // The screen's own shape, in steps that every video mode accepts.
        return (lines.toFloat() * width / height / 8).roundToInt() * 8 to lines
    }

    private fun refreshRate(): Float {
        settings.frameLimit.value?.toFloatOrNull()?.let { return it }
        val display = getSystemService(android.hardware.display.DisplayManager::class.java).getDisplay(Display.DEFAULT_DISPLAY)
        val fastest = display.supportedModes.maxOf { it.refreshRate }
        // A screen asked for more than the game draws only spends power and heat.
        return if (settings.frameLimit == FrameLimit.GAME) minOf(60f, fastest) else fastest
    }

    private fun start(command: List<String>, folder: File) {
        val (width, height) = desktopSize()
        val desktop = Desktop(applicationContext, width, height, refreshRate(), this)
        this.desktop = desktop
        val pointer = Pointer(this, desktop).also { it.trackpad = settings.touch == Touch.TRACKPAD }
        this.pointer = pointer
        root.addView(desktop.root, 0, FrameLayout.LayoutParams(width, height))
        root.addView(pointer, FrameLayout.LayoutParams(-1, -1))
        root.addOnLayoutChangeListener { _, _, _, _, _, _, _, _, _ -> root.post(::fit) }
        root.post(::fit)

        try {
            // The driver in this process and the programs find each other by this name.
            Os.setenv("WINE_ANDROID_SOCKET", "gamedeck-${Process.myPid()}", true)
            WineDriver.start(File(WindowsRuntime.folder(this), "lib/wine/aarch64-unix"), desktop)
        } catch (e: UnsatisfiedLinkError) {
            fail(e.message ?: e.toString())
            return
        }
        gamepads = Gamepads(this).also { it.start() }
        addScreenPad()
        addMenuButton()
        askForSound()

        // The library's process holds its screens and pictures; Android starts it again, as it was,
        // when the game is over. Not while a download runs in it.
        root.postDelayed(::closeLibrary, CLOSE_LIBRARY_AFTER)

        // The player may have left while everything was getting ready.
        if (!visible) pause()

        Report.started(this, appId, command)
        val process = wine.startDesktop(width, height, command, folder)
        Thread({
            val code = process.waitFor()
            Log.i(TAG, "the desktop ended with $code")
            // The driver normally ends this process by itself. If it is still here, finish the job.
            Thread.sleep(EXIT_GRACE)
            if (shown) leave() else fail(getString(R.string.ended_early, code))
        }, "wine").start()
        watchMemory()
    }

    private fun closeLibrary() {
        val manager = getSystemService(ActivityManager::class.java)
        @Suppress("DEPRECATION")
        val downloading = manager.getRunningServices(Int.MAX_VALUE)
            .any { it.service.className == DownloadService::class.java.name }
        if (downloading) return
        manager.runningAppProcesses.orEmpty().filter { it.processName == packageName }.forEach { Process.killProcess(it.pid) }
    }

    private var browser: SteamBrowser? = null

    private fun watchMemory() {
        val app = applicationContext
        val game = appId
        Thread({ if (game > 0) SteamCalls.collect(app, game) }, "steam-calls").apply { isDaemon = true }.start()
        Thread({
            var seconds = 0L
            while (true) {
                Report.sample(app, seconds)
                // Android does not say so to a game that it keeps running in the background.
                if (paused && !rested && Memory.runningOut(app)) runOnUiThread(::rest)
                browser?.look(SteamClient.signedIn(wine).let { it.isFile && "signed" in it.readText() })
                Thread.sleep(SAMPLE_EVERY * 1000)
                seconds += SAMPLE_EVERY
            }
        }, "memory").apply { isDaemon = true }.start()
    }

    /** Scales the desktop into the screen and tells the input layer where it went. */
    private fun fit() {
        val desktop = desktop ?: return
        if (root.width == 0) return
        var scaleX = root.width.toFloat() / desktop.width
        var scaleY = root.height.toFloat() / desktop.height
        if (!settings.stretch) {
            scaleX = minOf(scaleX, scaleY)
            scaleY = scaleX
        }
        val left = (root.width - desktop.width * scaleX) / 2
        val top = (root.height - desktop.height * scaleY) / 2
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
        root.postDelayed(::reveal, REVEAL_AFTER)
    }

    override fun desktopResized(width: Int, height: Int) = fit()

    override fun programWindowShown() = reveal()

    private fun reveal() {
        if (shown) return
        shown = true
        status.visibility = View.GONE
    }

    override fun cursorChanged(id: Int, width: Int, height: Int, hotspotX: Int, hotspotY: Int, pixels: IntArray?) {
        pointer?.setCursor(id, width, height, hotspotX, hotspotY, pixels)
    }

    override fun pointerCaptureChanged(capture: Boolean) {
        pointer?.captured = capture
    }

    override fun rumble(pad: Int, low: Int, high: Int, milliseconds: Int) {
        gamepads?.rumble(pad, low, high, milliseconds)
    }

    private fun addScreenPad() {
        screenPad?.let {
            it.release()
            root.removeView(it)
        }
        screenPad = null
        val gamepads = gamepads ?: return
        // A controller in the player's hands makes the drawn one only cover the picture.
        val wanted = settings.controls != Controls.HIDDEN && !gamepads.connected
        gamepads.setScreenPad(wanted && settings.controls == Controls.GAMEPAD)
        if (!wanted) return
        val pad = ScreenPad(this, settings.controls == Controls.KEYS, gamepads::sendScreenPad) { action, code ->
            desktop?.let { WineDriver.wine_keyboard_event(it.handle, action, code, 0) }
        }
        screenPad = pad
        root.addView(pad, root.indexOfChild(pointer) + 1, FrameLayout.LayoutParams(-1, -1))
    }

    private fun addMenuButton() {
        val button = TextView(this).apply {
            text = "≡"
            textSize = 22f
            gravity = Gravity.CENTER
            setTextColor(0xB0FFFFFF.toInt())
            setBackgroundColor(0x30000000)
            contentDescription = getString(R.string.game_menu)
            setOnClickListener { toggleMenu() }
        }
        val size = (40 * resources.displayMetrics.density).toInt()
        root.addView(button, FrameLayout.LayoutParams(size, size * 3 / 4, Gravity.TOP or Gravity.CENTER_HORIZONTAL))
    }

    private fun toggleMenu() {
        menu?.let {
            root.removeView(it)
            menu = null
            return
        }
        if (desktop == null) return
        val list = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            gravity = Gravity.CENTER
        }
        fun add(text: String, action: () -> Unit) {
            val button = Button(this).apply {
                this.text = text
                isAllCaps = false
                setOnClickListener {
                    toggleMenu()
                    action()
                }
            }
            list.addView(button, LinearLayout.LayoutParams((300 * resources.displayMetrics.density).toInt(), -2))
        }
        add(getString(R.string.resume_game)) {}
        add(getString(R.string.keyboard)) { showKeyboard() }
        val controls = resources.getStringArray(R.array.controls)
        add(getString(R.string.controls_value, controls[settings.controls.ordinal])) {
            change(settings.copy(controls = Controls.entries[(settings.controls.ordinal + 1) % Controls.entries.size]))
            addScreenPad()
        }
        val touch = resources.getStringArray(R.array.touch_modes)
        add(getString(R.string.touch_value, touch[settings.touch.ordinal])) {
            change(settings.copy(touch = Touch.entries[(settings.touch.ordinal + 1) % Touch.entries.size]))
            pointer?.trackpad = settings.touch == Touch.TRACKPAD
        }
        add(getString(if (settings.stretch) R.string.picture_stretched else R.string.picture_fitted)) {
            change(settings.copy(stretch = !settings.stretch))
            fit()
        }
        add(getString(R.string.copy_report)) { Report.copy(this, title()) }
        add(getString(R.string.quit_game)) { quit() }
        val scroll = ScrollView(this).apply {
            setBackgroundColor(0xD0000000.toInt())
            isFillViewport = true
            addView(list)
        }
        menu = scroll
        root.addView(scroll, FrameLayout.LayoutParams(-1, -1))
        list.getChildAt(0).requestFocus()
    }

    private fun change(next: GameSettings) {
        settings = next
        next.save(this, appId)
    }

    private fun showKeyboard() {
        val pointer = pointer ?: return
        pointer.softKeyboard = true
        pointer.requestFocus()
        val input = getSystemService(InputMethodManager::class.java)
        input.restartInput(pointer)
        input.showSoftInput(pointer, 0)
    }

    private fun quit() {
        lastRun(this).delete()
        say(getString(R.string.closing))
        status.visibility = View.VISIBLE
        Thread {
            resumeGame()
            wine.stop()
            Thread.sleep(EXIT_GRACE)
            leave()
        }.start()
    }

    private fun leave() {
        runOnUiThread {
            stopService(Intent(this, GameService::class.java))
            WinePrograms.signal(OsConstants.SIGKILL)
            finish()
            root.postDelayed({ Process.killProcess(Process.myPid()) }, 300)
        }
    }

    private fun fail(message: String) = runOnUiThread {
        val log = if (::wine.isInitialized && wine.log.isFile) wine.log.readText().takeLast(3000) else ""
        Log.e(TAG, "failed: $message\n$log")
        // This screen says what happened, so the library does not have to.
        lastRun(this).delete()
        root.removeAllViews()
        val text = TextView(this).apply {
            setTextColor(Color.WHITE)
            setTextIsSelectable(true)
            setPadding(48, 48, 48, 48)
            this.text = "${getString(R.string.game_failed)}\n$message\n\n$log"
        }
        val copy = Button(this).apply {
            setText(R.string.copy_report)
            setOnClickListener { Report.copy(this@GameActivity, title(), message) }
        }
        val close = Button(this).apply {
            setText(R.string.close)
            setOnClickListener { leave() }
        }
        val column = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            addView(close)
            addView(copy)
            addView(text)
        }
        root.addView(ScrollView(this).apply { addView(column) })
        close.requestFocus()
    }

    override fun dispatchKeyEvent(event: KeyEvent): Boolean {
        if (menu != null) return super.dispatchKeyEvent(event)
        if (gamepads?.key(event) == true) {
            // Both middle buttons together open the menu, for playing without touching the screen.
            if (event.keyCode == KeyEvent.KEYCODE_BUTTON_MODE && event.action == KeyEvent.ACTION_UP) toggleMenu()
            return true
        }
        val desktop = desktop
        if (desktop == null || desktop.handle == 0 || event.keyCode in SYSTEM_KEYS) return super.dispatchKeyEvent(event)
        return WineDriver.wine_keyboard_event(desktop.handle, event.action, event.keyCode, event.metaState) ||
            super.dispatchKeyEvent(event)
    }

    override fun dispatchGenericMotionEvent(event: MotionEvent): Boolean =
        (menu == null && gamepads?.motion(event) == true) || super.dispatchGenericMotionEvent(event)

    @Deprecated("Only called below Android 13")
    override fun onBackPressed() = toggleMenu()

    override fun onWindowFocusChanged(hasFocus: Boolean) {
        super.onWindowFocusChanged(hasFocus)
        if (hasFocus) {
            goFullscreen(underCamera = true)
            if (pointer?.captured == true) pointer?.requestPointerCapture()
        }
    }

    override fun onStart() {
        super.onStart()
        visible = true
        resumeGame()
        // A controller may have been plugged in or taken away meanwhile.
        addScreenPad()
    }

    /** A game nobody is looking at is stopped where it is, so it neither plays sound nor drains the battery. */
    override fun onStop() {
        screenPad?.release()
        visible = false
        if (desktop != null && !isFinishing) pause()
        super.onStop()
    }

    private fun pause() {
        paused = true
        rested = false
        freeze.run()
    }

    /**
     * Gives up a waiting game's memory. Until Android runs short of it the game keeps everything where
     * it is, and going back to it takes no time at all.
     */
    private fun rest() {
        if (!paused || rested) return
        rested = true
        WinePrograms.rest()
        // They have to be running to put their memory away, so they are stopped again a moment later.
        WinePrograms.signal(OsConstants.SIGCONT, browser?.paused.orEmpty())
        root.postDelayed(freeze, REST_TIME)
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
        root.removeCallbacks(freeze)
        // Steam's browser stays stopped, or it would grow again.
        WinePrograms.signal(OsConstants.SIGCONT, browser?.paused.orEmpty())
    }

    private fun askForSound() {
        val request = AudioFocusRequest.Builder(AudioManager.AUDIOFOCUS_GAIN)
            .setAudioAttributes(AudioAttributes.Builder().setUsage(AudioAttributes.USAGE_GAME).build())
            .build()
        audio = request
        getSystemService(AudioManager::class.java).requestAudioFocus(request)
    }

    override fun onDestroy() {
        audio?.let { getSystemService(AudioManager::class.java).abandonAudioFocusRequest(it) }
        super.onDestroy()
    }

    /** Splits a command line at spaces that are not inside quotes. */
    private fun split(line: String): List<String> =
        Regex("\"([^\"]*)\"|(\\S+)").findAll(line).map { it.groups[1]?.value ?: it.value }.toList()

    companion object {
        private const val TAG = "GameDeck"
        private const val EXTRA_APP = "app"
        private const val EXTRA_TITLE = "title"
        private const val EXTRA_STEAM = "steam"
        private const val EXTRA_SIGN_IN = "signin"
        private const val EXTRA_LAUNCH = "launch"
        private const val EXTRA_PROGRAM = "program"
        private const val EXTRA_VARIABLES = "variables"
        private const val DPI = 96
        private const val SAMPLE_EVERY = 3L
        private const val CLOSE_LIBRARY_AFTER = 10_000L
        private const val REST_TIME = 2_000L
        private const val REVEAL_AFTER = 20_000L
        private const val EXIT_GRACE = 4_000L
        private val SYSTEM_KEYS = setOf(
            KeyEvent.KEYCODE_BACK, KeyEvent.KEYCODE_VOLUME_UP, KeyEvent.KEYCODE_VOLUME_DOWN, KeyEvent.KEYCODE_VOLUME_MUTE,
        )

        private fun intent(context: Context, title: String) = Intent(context, GameActivity::class.java)
            .putExtra(EXTRA_TITLE, title)
            .putExtra(EXTRA_LAUNCH, System.currentTimeMillis())

        /** Holds the game's name while a game that has not shown a window is running. */
        fun lastRun(context: Context) = File(context.filesDir, "last-run")

        /** True while the game's process is alive, as when the player has only switched away from it. */
        fun running(context: Context) = context.getSystemService(android.app.ActivityManager::class.java)
            .runningAppProcesses.orEmpty().any { it.processName.endsWith(":game") }

        fun play(context: Context, appId: Int, title: String) =
            context.startActivity(intent(context, title).putExtra(EXTRA_APP, appId))

        fun openSteam(context: Context) =
            context.startActivity(intent(context, "Steam").putExtra(EXTRA_STEAM, true))
    }
}
