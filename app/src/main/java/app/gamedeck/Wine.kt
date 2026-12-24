package app.gamedeck

import android.content.Context
import java.io.File
import java.io.IOException
import java.util.concurrent.TimeUnit

/**
 * Runs Windows programs without a screen. Android does not let an app execute files it downloaded,
 * so every program is started through the system's own loader, which only reads them.
 */
class Wine(context: Context) {
    private val runtime = WindowsRuntime.folder(context)
    private val base = File(context.filesDir, "wine")
    private val prefix = File(base, "prefix")
    private val home = File(base, "home")
    private val temp = File(context.cacheDir, "wine")
    val log = File(base, "wine.log")

    /** Makes the folder that Windows programs see as their computer. Slow the first time only. */
    fun prepare() {
        for (folder in listOf(prefix, home, temp)) folder.mkdirs()
        log.delete()
        if (File(prefix, "system.reg").isFile) return
        run(300, "wineboot.exe", "--init")
        // The registry is on disk only once Wine's server has exited.
        server(60, "-w")
        if (!File(prefix, "system.reg").isFile) throw IOException("Windows did not finish setting itself up")
    }

    /** Starts one program and returns what it printed. */
    fun run(seconds: Long, vararg command: String): String {
        val before = log.length()
        start(seconds, listOf(File(runtime, "lib/wine/aarch64-unix/wine").path) + command)
        return log.readText().drop(before.toInt()).trim()
    }

    /** Ends everything still running. */
    fun stop() {
        try {
            server(10, "-k")
        } catch (e: IOException) {
            return
        }
    }

    private fun server(seconds: Long, argument: String) =
        start(seconds, listOf(File(runtime, "bin/wineserver").path, argument))

    private fun start(seconds: Long, command: List<String>) {
        val process = ProcessBuilder(listOf("/system/bin/linker64") + command)
            .directory(prefix)
            .redirectErrorStream(true)
            .redirectOutput(ProcessBuilder.Redirect.appendTo(log))
            .apply { environment().putAll(environment) }
            .start()
        if (!process.waitFor(seconds, TimeUnit.SECONDS)) {
            process.destroyForcibly()
            throw IOException("No answer after $seconds seconds")
        }
        val code = process.exitValue()
        if (code != 0) throw IOException("Exit code $code")
    }

    private val environment
        get() = mapOf(
            "WINEPREFIX" to prefix.path,
            "LD_LIBRARY_PATH" to File(runtime, "lib").path,
            "HOME" to home.path,
            "TMPDIR" to temp.path,
            // Proton's user name, so saved games are where they are on a PC with Proton.
            "USER" to "steamuser",
            "LANG" to "en_US.UTF-8",
            "LC_ALL" to "en_US.UTF-8",
            "WINEDEBUG" to "fixme-all",
            // Start menu entries mean nothing here.
            "WINEDLLOVERRIDES" to "winemenubuilder.exe=d",
            // FEX reads its settings from inside Windows, where Z: is the root folder.
            "FEX_APP_CONFIG_LOCATION" to "Z:" + File(runtime, "share/fex-emu").path.replace('/', '\\') + "\\",
        )
}
