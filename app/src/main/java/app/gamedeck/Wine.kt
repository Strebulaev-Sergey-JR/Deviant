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
 * [ownDirect3D] has games draw through Deviant's own Direct3D instead of the ready-made one.
 * [ownTranslator] has Deviant's own translator run their instructions instead of FEX.
 * [store] names what is kept for the next run, see [caches].
 * [saving] moves what the programs do not use out of memory, see [Savings].
 */
class Wine(
    private val context: Context,
    private val extra: Map<String, String> = emptyMap(),
    private val ownDirect3D: Boolean = false,
    private val ownTranslator: Boolean = false,
    private val store: String = "windows",
    private val saving: Boolean = true,
) {
    private val runtime = WindowsRuntime.folder(context)
    private val base = File(context.filesDir, "wine")
    val prefix = File(base, "prefix")
    private val home = File(base, "home")
    private val temp = File(context.cacheDir, "wine")
    // Kept with the app's files: Android empties caches when space runs short, and then games stutter again.
    private val shaders = File(context.filesDir, "shaders")
    val log = File(base, "wine.log")
    private val older by lazy { Phone.olderTranslator(context) }
    private val translatorLogs = File(temp, "dxvk")

    /** Makes the folder that Windows programs see as their computer. Slow the first time only. */
    fun prepare() {
        setUp()
        dropKeyboard()
        chooseDirect3D()
        addTranslator()
        writeRegistry()
    }

    private val version get() = "${runtime.name} $PREFIX_VERSION" + if (older) " older" else ""

    /** Whether the folder is there and made with this runtime. */
    val made: Boolean
        get() = File(prefix, ".gamedeck").let { it.isFile && it.readText() == version } && File(prefix, "system.reg").isFile

    private fun setUp() {
        // Of versions before this one, where all programs shared what they kept, up to a gigabyte.
        if (File(shaders, "fex").exists()) shaders.deleteRecursively()
        for (folder in listOf(prefix, home, temp, shaders)) folder.mkdirs()
        log.delete()
        translatorLogs.deleteRecursively()
        translatorLogs.mkdirs()
        if (made) return
        // An earlier try that was cut off may still be running, and would write its registry over the new one.
        stop()
        val libraries = WindowsLibraries(runtime, prefix)
        libraries.link()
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

    /**
     * Whose Direct3D lies where games look for it. Deviant's own keeps the ready-made one beside it,
     * for Steam's windows and for the versions of Direct3D it does not have yet.
     */
    private fun chooseDirect3D() {
        val app = context.packageManager.getPackageInfo(context.packageName, 0).lastUpdateTime
        val choice = if (ownDirect3D) "own $app" else "ready"
        val done = File(prefix, ".direct3d")
        if ((if (done.isFile) done.readText() else "ready") == choice) return
        done.writeText("unfinished")
        for ((architecture, system) in SYSTEM_FOLDERS) {
            val folder = File(prefix, "drive_c/windows/$system")
            val beside = File(folder, "ready").apply { mkdirs() }
            for (name in OWN_LIBRARIES) {
                val ready = File(runtime, "lib/wine/${if (older) "dxvk-legacy" else "dxvk"}/$architecture/$name")
                val target = File(folder, name)
                target.delete()
                if (ownDirect3D) {
                    if (ready.isFile) link(ready, File(beside, name))
                    context.assets.open("d3d/$architecture/$name").use { from -> target.outputStream().use { from.copyTo(it) } }
                } else if (ready.isFile) {
                    link(ready, target)
                }
            }
        }
        done.writeText(choice)
    }

    /** Deviant's own translator lies beside the ready-made one; the registry says which of them is used. */
    private fun addTranslator() {
        if (!ownTranslator) return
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
        val choice = "$REGISTRY_VERSION $version " + if (ownTranslator) "own" else "ready"
        if (done.isFile && done.readText() == choice) return
        done.delete()
        stop()
        Registry(File(prefix, "user.reg")).apply {
            chooseGraphics()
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
        for ((machine, own, kept) in listOf(
            Triple("amd64", TRANSLATOR_64, ".translator-ready"),
            Triple("x86", TRANSLATOR_32, ".translator-ready-32"),
        )) {
            val key = "Software\\Microsoft\\Wow64\\$machine"
            // What was there before is kept, to be put back.
            val ready = File(prefix, kept)
            val named = text(key, null)
            if (named != null && named != own) ready.writeText(named)
            if (ownTranslator) set(key, null, own)
            else if (ready.isFile) set(key, null, ready.readText())
            else clear(key, null)
        }
    }

    /** Puts the translators from DirectX and OpenGL to Vulkan where Windows programs look for them. */
    private fun addGraphics() {
        File(prefix, ".direct3d").delete()
        // Setting Windows up anew also names the ready-made translator again.
        File(prefix, ".registry").delete()
        for ((folder, names) in TRANSLATORS) {
            for ((architecture, system) in SYSTEM_FOLDERS) {
                val from = if (older && folder == "dxvk") "dxvk-legacy" else folder
                for (name in names) {
                    val source = File(runtime, "lib/wine/$from/$architecture/$name.dll")
                    val target = File(prefix, "drive_c/windows/$system/$name.dll")
                    if (!source.isFile) {
                        // A runtime without one of the older DXVK's libraries: the newer one's would not work.
                        if (from != folder) target.delete()
                        continue
                    }
                    link(source, target)
                }
            }
        }
    }

    /**
     * Games get the translators. So does Steam where the older DXVK runs, since it takes what the
     * phone's driver has. The newer one leaves Steam's window empty when it finds that driver
     * wanting, so there Steam gets Wine's own Direct3D. This is in the registry, not in the
     * environment, because Steam starts the games and they must not inherit its choice.
     */
    private fun Registry.chooseGraphics() {
        for (name in TRANSLATORS.values.flatten()) set("Software\\Wine\\DllOverrides", name, "native,builtin")
        for (program in listOf("steam.exe", "steamwebhelper.exe")) {
            val key = "Software\\Wine\\AppDefaults\\$program\\DllOverrides"
            if (older) clear(key) else for (name in TRANSLATORS.getValue("dxvk")) set(key, name, "builtin")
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
        return log.readText().drop(before.toInt()).lines().filterNot(OF_WINE::containsMatchIn).joinToString("\n").trim()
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

    /** Ends everything still running. */
    fun stop() {
        try {
            server(20, "-k")
        } catch (e: IOException) {
            return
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
     * own, which goes when the game does. FEX also reads the list of all code in it into the memory of
     * every program, so a game must not get Steam's. Steam alone would fill half a gigabyte: with half
     * of that it starts nearly as fast, and with less no faster than without any.
     */
    fun caches(name: String): Map<String, String> {
        val folder = File(shaders, name)
        val code = File(folder, "fex")
        code.mkdirs()
        val path = windowsPath(folder)
        // Steam's own windows have few textures, and theirs change all the time.
        val textures = if (saving && name != STEAM) mapOf("GAMEDECK_TEXTURE_STORE" to "$path\\textures") else emptyMap()
        return textures + mapOf(
            "MESA_SHADER_CACHE_DIR" to folder.path,
            "DXVK_SHADER_CACHE_PATH" to path,
            "DXVK_STATE_CACHE_PATH" to path,
            "VKD3D_SHADER_CACHE_PATH" to path,
            "GAMEDECK_SHADER_CACHE" to path,
            "FEX_DISKCACHEPATH" to windowsPath(code) + "\\",
            "FEX_DISKCACHEMAXFILESIZE" to (256L shl 20).toString(),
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
            // Tracing more than that, Vulkan's calls above all, would slow the game it describes.
            "WINEDEBUG" to "fixme-all,+loaddll",
            // Turnip says in Android's log how far it got in starting up.
            "TU_DEBUG" to "startup",
            // Proton would hand Steam's own libraries over to a Linux Steam, which a phone has not got.
            "PROTON_DISABLE_LSTEAMCLIENT" to "1",
            // Start menu entries mean nothing here.
            "WINEDLLOVERRIDES" to OVERRIDES,
            // The app scales the picture itself; Wine's own fullscreen scaling would be a second pass.
            "WINE_DISABLE_FULLSCREEN_HACK" to "1",
            // OpenGL games go through Vulkan as well.
            "GALLIUM_DRIVER" to "zink",
            "MESA_DISK_CACHE_DATABASE" to "1",
            // The older DXVK says what it made of the graphics chip only in files of its own.
            "DXVK_LOG_PATH" to windowsPath(translatorLogs),
            "GST_PLUGIN_SYSTEM_PATH_1_0" to File(runtime, "lib/gstreamer-1.0").path,
            "WINE_GST_REGISTRY_DIR" to shaders.path,
            // FEX reads its settings from inside Windows, where Z: is the root folder.
            "FEX_APP_CONFIG_LOCATION" to windowsPath(File(runtime, "share/fex-emu")) + "\\",
            // Translated code is kept for the next run only when asked.
            "FEX_DISKCACHE" to "1",
            "FEX_PROFILESTATS" to "0",
            // Waiting for one another without a round trip to Wine's server each time.
            "WINEFSYNC" to "1",
            // Lets each program move its memory out of the way when the player looks elsewhere.
            "LD_PRELOAD" to File(context.applicationInfo.nativeLibraryDir, "libgamedeck_rest.so").path,
        ) + caches(store) + graphics(context) + textures() + (if (saving) Savings.variables(context) else emptyMap()) +
            Pace.variables(context) + extra
    }

    /**
     * A PC game's textures do not fit beside everything else on a phone with little memory, and the
     * game ends when they run out. The older translator and our own can load the large ones at half size.
     */
    private fun textures(): Map<String, String> {
        return if ((older || ownDirect3D) && Memory.little(context)) mapOf("GAMEDECK_TEXTURE_SKIP" to "1") else emptyMap()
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
        const val OVERRIDES = "winemenubuilder.exe=d"

        /** The [store] of Steam's client, whose programs all games share. */
        const val STEAM = "steam"

        /** Removes what was kept for a game. */
        fun forget(context: Context, appId: Int) {
            File(context.filesDir, "shaders/$appId").deleteRecursively()
        }

        /** Raise when [prepare] starts doing something more, so existing installs do it too. */
        private const val PREFIX_VERSION = 7

        /** The same for what [writeRegistry] writes. */
        private const val REGISTRY_VERSION = 1

        /**
         * Services of Windows that no game needs, each a process holding memory beside it: the
         * on-screen keyboard, the log of events and printing.
         */
        private val UNUSED_SERVICES = listOf("TabletInputService", "eventlog", "Spooler")

        /** Where 64-bit and 32-bit programs find the libraries of Windows. */
        val SYSTEM_FOLDERS = listOf("aarch64-windows" to "system32", "i386-windows" to "syswow64")

        /** Deviant's own translator for 32-bit and for 64-bit programs, and where Windows looks up its name. */
        private const val TRANSLATOR_32 = "gamedeckcpu32.dll"
        private const val TRANSLATOR_64 = "gamedeckcpu64.dll"

        /** What Deviant has of its own of Direct3D. */
        private val OWN_LIBRARIES = listOf("d3d8.dll", "d3d9.dll", "d3d10core.dll", "d3d11.dll", "dxgi.dll")

        private val TRANSLATORS = mapOf(
            "dxvk" to listOf("d3d8", "d3d9", "d3d10core", "d3d11", "dxgi"),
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
