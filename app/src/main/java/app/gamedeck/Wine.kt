package app.gamedeck

import android.content.Context
import android.system.ErrnoException
import android.system.Os
import app.gamedeck.play.Pace
import java.io.File
import java.io.IOException
import java.util.concurrent.TimeUnit

/**
 * Runs Windows programs. Android does not let an app execute files it downloaded, so every program is
 * started through the system's own loader, which only reads them.
 *
 * [extra] are variables for this run on top of the ones every Windows program gets here.
 * Games draw with Deviant's own Direct3D, and Deviant's own translator runs their instructions.
 */
class Wine(
    private val context: Context,
    private val extra: Map<String, String> = emptyMap(),
    private val store: String = "windows",
    private val saving: Boolean = true,
    logName: String = "wine.log",
) {
    private val runtime = WindowsRuntime.folder(context)
    private val base = File(context.filesDir, "wine")
    val prefix = File(base, "prefix")
    private val home = File(base, "home")
    private val temp = File(context.cacheDir, "wine")
    // Kept with the app's files: Android empties caches when space runs short, and then games stutter again.
    private val shaders = File(context.filesDir, "shaders")
    val log = File(base, logName)

    /** Makes the folder that Windows programs see as their computer. Slow the first time only. */
    fun prepare() {
        setUp()
        dropKeyboard()
        addDirect3D()
        addTranslator()
        writeRegistry()
    }

    private val version get() = "${runtime.name} $PREFIX_VERSION"

    /** Whether the folder is there and made with this runtime. */
    val made: Boolean
        get() = File(prefix, ".gamedeck").let { it.isFile && it.readText() == version } && File(prefix, "system.reg").isFile

    private fun setUp() {
        // Of versions before this one, where all programs shared what they kept, up to a gigabyte.
        if (File(shaders, "fex").exists()) shaders.deleteRecursively()
        for (folder in listOf(prefix, home, temp, shaders)) folder.mkdirs()
        log.delete()
        // What the DXGI of earlier versions wrote.
        File(temp, "dxvk").deleteRecursively()
        if (made) return
        // An earlier try that was cut off may still be running, and would write its registry over the new one.
        stop()
        val libraries = WindowsLibraries(runtime, prefix)
        libraries.link()
        // Before Windows is set up: the runtime names our translator as what runs x86 instructions, and
        // setting up runs 32-bit and 64-bit x86 programs itself.
        addTranslator()
        // Before Windows looks for fonts. Those that move into its folder later are struck off its list
        // at the next start, and without Tahoma Steam's windows never open.
        addFonts()
        // A first setup that was cut off leaves a registry with next to nothing in it, by which Windows
        // finds none of its programs, and a note that all is up to date. It begins anew then.
        val before = File(prefix, ".gamedeck").isFile && File(prefix, "system.reg").isFile
        if (!before) for (name in listOf("system.reg", ".update-timestamp")) File(prefix, name).delete()
        run(600, "C:\\windows\\system32\\wineboot.exe", if (before) "--update" else "--init")
        // The registry is on disk only once Wine's server has exited.
        server(120, "-w")
        if (!File(prefix, "system.reg").isFile) throw IOException("Windows did not finish setting itself up")
        libraries.replaceCopies()
        addGraphics()
        File(prefix, ".gamedeck").writeText(version)
    }

    /**
     * The runtime comes without the on-screen keyboard of Windows, but earlier versions left a copy
     * in the folder of Windows, and Wine's desktop starts whatever lies there.
     */
    private fun dropKeyboard() {
        for ((_, system) in SYSTEM_FOLDERS) File(prefix, "drive_c/windows/$system/tabtip.exe").delete()
    }

    /** Deviant's own Direct3D goes where games look for it. */
    private fun addDirect3D() {
        val app = context.packageManager.getPackageInfo(context.packageName, 0).lastUpdateTime.toString()
        val done = File(prefix, ".direct3d")
        if (done.isFile && done.readText() == app) return
        done.writeText("unfinished")
        for ((architecture, system) in SYSTEM_FOLDERS) {
            val folder = File(prefix, "drive_c/windows/$system")
            // Where earlier versions kept a ready-made DXGI for Direct3D 12.
            File(folder, "ready").deleteRecursively()
            for (name in if (system == "system32") OWN_LIBRARIES + OWN_ENGINE else OWN_LIBRARIES) {
                val target = File(folder, name)
                // May be a link into the runtime, which must not be written through.
                target.delete()
                context.assets.open("d3d/$architecture/$name").use { from -> target.outputStream().use { from.copyTo(it) } }
            }
        }
        done.writeText(app)
    }

    /** Deviant's own translator, which the registry names as what runs x86 instructions. */
    private fun addTranslator() {
        val app = context.packageManager.getPackageInfo(context.packageName, 0).lastUpdateTime.toString()
        val done = File(prefix, ".translator")
        if (done.isFile && done.readText() == app) return
        for (name in listOf(TRANSLATOR_32, TRANSLATOR_64)) {
            val target = File(prefix, "drive_c/windows/system32/$name")
            target.delete()
            context.assets.open("cpu/$name").use { from -> target.outputStream().use { from.copyTo(it) } }
        }
        done.writeText(app)
    }

    /** All that Windows is to know from its registry, in one go. */
    private fun writeRegistry() {
        val done = File(prefix, ".registry")
        val choice = "$REGISTRY_VERSION $version"
        if (done.isFile && done.readText() == choice) return
        done.delete()
        stop()
        Registry(File(prefix, "user.reg")).apply {
            chooseGraphics()
            chooseFonts()
            // Without a taskbar Windows puts the icons of programs in the tray, such as Steam's, into a
            // small window of their own, which lies over the game.
            set("Software\\Wine\\Explorer", "ShowSystray", 0)
            save()
        }
        Registry(File(prefix, "system.reg")).apply {
            // Number 4 is for those that are not started at all.
            for (service in UNUSED_SERVICES) set("System\\ControlSet001\\Services\\$service", "Start", 4)
            chooseTranslator()
            save()
        }
        done.writeText(choice)
    }

    /**
     * What runs x86 instructions. The registry names it, once for 32-bit programs and once for
     * 64-bit ones, and for all of them alike.
     */
    private fun Registry.chooseTranslator() {
        for ((machine, own) in listOf("amd64" to TRANSLATOR_64, "x86" to TRANSLATOR_32)) {
            set("Software\\Microsoft\\Wow64\\$machine", null, own)
        }
    }

    /** Puts the translators from DirectX and OpenGL to Vulkan where Windows programs look for them. */
    private fun addGraphics() {
        File(prefix, ".direct3d").delete()
        // Setting Windows up anew also writes its registry anew.
        File(prefix, ".registry").delete()
        for ((folder, names) in TRANSLATORS) {
            for ((architecture, system) in SYSTEM_FOLDERS) {
                for (name in names) {
                    val source = File(runtime, "lib/wine/$folder/$architecture/$name.dll")
                    if (source.isFile) link(source, File(prefix, "drive_c/windows/$system/$name.dll"))
                }
            }
        }
    }

    /**
     * Games get Deviant's Direct3D and the translators to Vulkan. Steam's own windows are drawn by
     * Wine's Direct3D. This is in the registry, not in the environment, because Steam starts the games
     * and they must not inherit its choice.
     *
     * A phone without what Deviant's Direct3D draws with gets Wine's as well: it asks less of the chip.
     * Wine's draws with Vulkan, also DirectDraw and what is older: its way through OpenGL finds no
     * picture format here.
     */
    private fun Registry.chooseGraphics() {
        val direct3d = OWN_LIBRARIES.map { it.removeSuffix(".dll") }
        val own = if (Phone.drawsOwn(context)) "native,builtin" else "builtin"
        for (name in direct3d) set("Software\\Wine\\DllOverrides", name, own)
        for (name in TRANSLATORS.values.flatten()) set("Software\\Wine\\DllOverrides", name, "native,builtin")
        set("Software\\Wine\\Direct3D", "renderer", "vulkan")
        for (program in listOf("steam.exe", "steamwebhelper.exe")) {
            val key = "Software\\Wine\\AppDefaults\\$program\\DllOverrides"
            for (name in direct3d) set(key, name, "builtin")
            // Steam's windows are left as they were.
            set("Software\\Wine\\AppDefaults\\$program\\Direct3D", "renderer", "gl")
        }
    }

    /**
     * Fonts of Windows that may not be given away, each drawn with the nearest one that there is.
     * Where a game or a redistributable brings the real one, Wine takes that.
     */
    private fun Registry.chooseFonts() {
        for ((own, names) in STAND_INS) {
            for (name in names) set("Software\\Wine\\Fonts\\Replacements", name, own)
        }
    }

    private fun addFonts() {
        val fonts = File(prefix, "drive_c/windows/Fonts")
        fonts.mkdirs()
        for (folder in listOf("share/wine/fonts", "share/fonts")) {
            val files = File(runtime, folder).walkTopDown().filter { it.extension.lowercase() in setOf("ttf", "ttc") }
            for (source in files) addFont(source, fonts)
        }
        WindowsRuntime.asianFont?.let { addFont(it, fonts) }
        // The phone's fonts for scripts that none of the runtime's has all letters of.
        for (source in File("/system/fonts").listFiles().orEmpty()) {
            if (PHONE_FONTS.any { source.name.startsWith("$it-Regular.") || source.name.startsWith("$it-VF.") }) {
                addFont(source, fonts)
            }
        }
    }

    private fun addFont(source: File, fonts: File) {
        val link = File(fonts, source.name).path
        try {
            // One into an older runtime leads nowhere.
            if (Os.readlink(link) != source.path) Os.remove(link)
        } catch (e: ErrnoException) {
            // Not there, or a font that a program brought along.
        }
        try {
            Os.symlink(source.path, link)
        } catch (e: ErrnoException) {
            // Already there.
        }
    }

    /** Starts one program, waits for it and returns what it printed, without what Wine says of itself. */
    fun run(seconds: Long, vararg command: String): String {
        val before = log.length()
        wait(seconds, start(listOf(loader) + command, prefix))
        return LogFile.end(log, from = before).lines().filterNot(OF_WINE::containsMatchIn).joinToString("\n").trim()
    }

    /**
     * Runs one program until it ends by itself or it is [enough], which is asked twice a second.
     * Gives what it ended with, or null if it was stopped.
     */
    fun watch(command: List<String>, enough: () -> Boolean): Int? {
        val process = start(listOf(loader) + command, prefix)
        try {
            while (!process.waitFor(500, TimeUnit.MILLISECONDS)) if (enough()) return null
            return process.exitValue()
        } finally {
            if (process.isAlive) process.destroyForcibly().waitFor()
        }
    }

    /** Starts a program in a desktop of its own, shown by this app's driver. */
    fun startDesktop(width: Int, height: Int, command: List<String>, folder: File): Process = start(
        // By its whole path, or Wine would start it through one more program, which stays beside it.
        // A desktop not named "shell" has no taskbar.
        listOf(loader, "C:\\windows\\system32\\explorer.exe", "/desktop=game,${width}x$height,android") + command,
        folder,
    )

    /** Whether this runtime's Windows can give a desktop another size while programs run on it. */
    val resizes: Boolean by lazy {
        try {
            SCREEN_KEY in File(runtime, "lib/wine/aarch64-unix/win32u.so").readBytes().toString(Charsets.ISO_8859_1)
        } catch (e: IOException) {
            false
        }
    }

    /** Gives the desktop started by [startDesktop] another size. False where Windows has not taken it. */
    fun resize(width: Int, height: Int): Boolean {
        temp.mkdirs()
        val program = File(temp, "screen.exe")
        context.assets.open("d3d/aarch64-windows/screen.exe").use { from -> program.outputStream().use { from.copyTo(it) } }
        val began = System.nanoTime()
        return watch(listOf(windowsPath(program), "$width", "$height")) { System.nanoTime() - began > TimeUnit.SECONDS.toNanos(RESIZE_WAIT) } == 0
    }

    /** Ends everything still running. */
    fun stop() {
        try {
            server(20, "-k")
        } catch (e: IOException) {
            return
        }
    }

    /** Waits until no Windows program runs any more, for at most so long. */
    fun settle(seconds: Long) {
        try {
            server(seconds, "-w")
        } catch (e: IOException) {
            // Whatever still runs is ended by [stop].
        }
    }

    private val loader get() = File(runtime, "lib/wine/aarch64-unix/wine").path

    private fun server(seconds: Long, argument: String) =
        wait(seconds, start(listOf(File(runtime, "bin/wineserver").path, argument), prefix))

    private fun start(command: List<String>, folder: File): Process = ProcessBuilder(listOf("/system/bin/linker64") + command)
        .directory(folder)
        .redirectErrorStream(true)
        .redirectOutput(ProcessBuilder.Redirect.appendTo(log))
        .apply { environment().putAll(variables()) }
        .start()

    private fun wait(seconds: Long, process: Process) {
        val ended = try {
            process.waitFor(seconds, TimeUnit.SECONDS)
        } catch (e: InterruptedException) {
            process.destroyForcibly()
            throw e
        }
        if (!ended) {
            process.destroyForcibly()
            throw IOException("No answer after $seconds seconds")
        }
        val code = process.exitValue()
        if (code != 0) throw IOException("Exit code $code")
    }

    /**
     * Where programs keep the shaders and the code translated for them. Each game has a folder of its
     * own, which goes when the game does.
     */
    fun caches(name: String): Map<String, String> {
        val folder = File(shaders, name)
        folder.mkdirs()
        // What the translator of earlier versions kept, up to a quarter of a gigabyte.
        File(folder, "fex").deleteRecursively()
        val path = windowsPath(folder)
        // Steam's own windows have few textures, and theirs change all the time.
        val textures = if (saving && name != STEAM) mapOf("GAMEDECK_TEXTURE_STORE" to "$path\\textures") else emptyMap()
        return textures + mapOf(
            "MESA_SHADER_CACHE_DIR" to folder.path,
            "VKD3D_SHADER_CACHE_PATH" to path,
            "GAMEDECK_SHADER_CACHE" to path,
        )
    }

    private fun variables(): Map<String, String> {
        return mapOf(
            "WINEPREFIX" to prefix.path,
            "LD_LIBRARY_PATH" to File(runtime, "lib").path,
            "HOME" to home.path,
            "TMPDIR" to temp.path,
            // Proton's user name, so saved games are where they are on a PC with Proton.
            "USER" to "steamuser",
            "LANG" to "en_US.UTF-8",
            "LC_ALL" to "en_US.UTF-8",
            // Which libraries of its own a program loaded says what it is made with, for a report.
            // "+msgbox" writes the words of a message box, which the app says again: see WindowsMessages.
            // Tracing more than that, Vulkan's calls above all, would slow the game it describes.
            "WINEDEBUG" to "fixme-all,+loaddll,+msgbox",
            // Turnip says in Android's log how far it got in starting up.
            "TU_DEBUG" to "startup",
            // A program built with Qt that shows web pages, as a launcher of a publisher does: as for the
            // ones built on Chromium directly, which Wine itself sees to, no sandbox and one process to draw.
            "QTWEBENGINE_DISABLE_SANDBOX" to "1",
            "QTWEBENGINE_CHROMIUM_FLAGS" to "--no-sandbox --in-process-gpu",
            // Proton would hand Steam's own libraries over to a Linux Steam, which a phone has not got.
            "PROTON_DISABLE_LSTEAMCLIENT" to "1",
            // Start menu entries mean nothing here.
            "WINEDLLOVERRIDES" to OVERRIDES,
            // The app scales the picture itself; Wine's own fullscreen scaling would be a second pass.
            "WINE_DISABLE_FULLSCREEN_HACK" to "1",
            // OpenGL games go through Vulkan as well.
            "GALLIUM_DRIVER" to "zink",
            "MESA_DISK_CACHE_DATABASE" to "1",
            "GST_PLUGIN_SYSTEM_PATH_1_0" to File(runtime, "lib/gstreamer-1.0").path,
            "WINE_GST_REGISTRY_DIR" to shaders.path,
            // Waiting for one another without a round trip to Wine's server each time.
            "WINEFSYNC" to "1",
            // Lets each program move its memory out of the way when the player looks elsewhere.
            "LD_PRELOAD" to File(context.applicationInfo.nativeLibraryDir, "libgamedeck_rest.so").path,
        ) + caches(store) + graphics(context) + textures() + (if (saving) Savings.variables(context) else emptyMap()) +
            Pace.variables(context) + extra
    }

    /**
     * A PC game's textures do not fit beside everything else on a phone with little memory, and the
     * game ends when they run out. Our Direct3D can load the large ones at half size, and gives up
     * sooner those that nothing has looked at.
     */
    private fun textures(): Map<String, String> {
        return if (Memory.little(context)) mapOf("GAMEDECK_TEXTURE_SKIP" to "1", "GAMEDECK_TEXTURE_IDLE" to "10000") else emptyMap()
    }

    /**
     * Qualcomm chips get the runtime's own driver, which is far ahead of the ones phones ship with.
     * Elsewhere Wine uses the phone's driver, with our layer adding the BC textures that PC games are
     * made with and most of these drivers cannot read. Where the driver can, the layer does nothing.
     */
    private fun graphics(context: Context): Map<String, String> = if (Phone.adreno) {
        mapOf("WINE_ANDROID_VULKAN_HAL" to File(runtime, "lib/libvulkan_freedreno.so").path)
    } else {
        mapOf(
            "WINE_ANDROID_VULKAN_LAYER" to File(context.applicationInfo.nativeLibraryDir, "libgamedeck_bcn.so").path,
            // Wine loads a layer only when this is set too; it was made for one that records shaders.
            "FOSSILIZE_DUMP_PATH" to shaders.path,
        )
    }

    companion object {
        /** A thread's number stands before each of its messages. */
        private val OF_WINE = Regex("^([0-9a-f]{4}:|fsync: )")

        /** Libraries and programs that are not Windows' own, or not to be had at all. */
        // Steam's overlay puts itself into a game and into its drawing. A phone goes off under one game
        // with Valve's client, and without it the client and playing with others stay as they were.
        const val OVERRIDES = "winemenubuilder.exe=d;gameoverlayrenderer,gameoverlayrenderer64=d"

        /** The [store] of Steam's client, whose programs all games share. */
        const val STEAM = "steam"

        /** Removes what was kept for a game. */
        fun forget(context: Context, appId: Int) {
            File(context.filesDir, "shaders/$appId").deleteRecursively()
        }

        /** Raise when [prepare] starts doing something more, so existing installs do it too. */
        private const val PREFIX_VERSION = 10

        /** The same for what [writeRegistry] writes. */
        private const val REGISTRY_VERSION = 4

        /**
         * Services of Windows that no game needs, each a process holding memory beside it: the
         * on-screen keyboard, the log of events and printing.
         */
        private val UNUSED_SERVICES = listOf("TabletInputService", "eventlog", "Spooler")

        /** The key of the registry by which Deviant's Wine knows the size of the desktop. */
        private const val SCREEN_KEY = "Software\\Deviant"

        /** How many seconds a change of the desktop's size may take. */
        private const val RESIZE_WAIT = 30L

        /** For each font that is there, the names of Windows' fonts that it stands in for. */
        private val STAND_INS = listOf(
            "Tahoma" to listOf("Verdana", "Segoe UI", "Segoe UI Light", "Segoe UI Semibold", "Segoe UI Semilight"),
            "Arial" to listOf(
                "Arial Black", "Calibri", "Candara", "Century Gothic", "Comic Sans MS", "Corbel",
                "Franklin Gothic Medium", "Impact", "Lucida Sans Unicode", "Trebuchet MS",
            ),
            "Times New Roman" to listOf("Book Antiqua", "Cambria", "Constantia", "Garamond", "Palatino Linotype"),
            "Courier New" to listOf("Consolas", "Lucida Console"),
        )

        /** Of the fonts that Android has, by the beginning of their files' names. */
        private val PHONE_FONTS = listOf(
            "NotoNaskhArabic", "NotoSansArmenian", "NotoSansBengali", "NotoSansDevanagari", "NotoSansGeorgian",
            "NotoSansHebrew", "NotoSansTamil", "NotoSansTelugu", "NotoSansThai",
        )

        /** Where 64-bit and 32-bit programs find the libraries of Windows. */
        val SYSTEM_FOLDERS = listOf("aarch64-windows" to "system32", "i386-windows" to "syswow64")

        /** Deviant's own translator for 32-bit and for 64-bit programs, and where Windows looks up its name. */
        private const val TRANSLATOR_32 = "gamedeckcpu32.dll"
        private const val TRANSLATOR_64 = "gamedeckcpu64.dll"

        /** What Deviant has of its own of Direct3D. */
        private val OWN_LIBRARIES = listOf("d3d8.dll", "d3d9.dll", "d3d10core.dll", "d3d11.dll", "dxgi.dll")

        /** What draws for 32-bit games without being translated itself. */
        private const val OWN_ENGINE = "d3dnative.dll"

        private val TRANSLATORS = mapOf(
            "vkd3d-proton" to listOf("d3d12", "d3d12core"),
            "mesa-wgl" to listOf("opengl32", "libgallium_wgl"),
        )

        /** Puts a link to [source] at [target], in place of whatever is there. */
        fun link(source: File, target: File) {
            target.delete()
            Os.symlink(source.path, target.path)
        }

        /** [file] as Windows programs see it: every prefix has the whole file system as drive Z:. */
        fun windowsPath(file: File): String = "Z:" + file.absolutePath.replace('/', '\\')
    }
}
