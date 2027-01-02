package app.gamedeck.stores

import android.content.Context
import app.gamedeck.Explained
import app.gamedeck.R
import app.gamedeck.Wine
import app.gamedeck.play.Programs
import java.io.File
import java.io.IOException
import java.net.HttpURLConnection
import java.net.URL

/**
 * Puts EA's or Ubisoft's launcher into Windows, from the company's own address, for a game that runs
 * only through it. The player signs in to it in its own window.
 */
object Launchers {
    private class Launcher(val title: String, val address: String, val arguments: List<String>, val program: String)

    private val EA = Launcher(
        "EA app",
        "https://origin-a.akamaihd.net/EA-Desktop-Client-Download/installer-releases/EAappInstaller.exe",
        listOf("/quiet", "/norestart"),
        "Program Files/Electronic Arts/EA Desktop/EA Desktop/EADesktop.exe",
    )

    private val UBISOFT = Launcher(
        "Ubisoft Connect",
        "https://static3.cdn.ubi.com/orbit/launcher_installer/UbisoftConnectInstaller.exe",
        listOf("/S"),
        "Program Files (x86)/Ubisoft/Ubisoft Game Launcher/UbisoftConnect.exe",
    )

    private fun of(kind: LauncherKind) = when (kind) {
        LauncherKind.EA -> EA
        LauncherKind.UBISOFT -> UBISOFT
        LauncherKind.OTHER -> null
    }

    fun title(kind: LauncherKind): String? = of(kind)?.title

    private fun there(wine: Wine, launcher: Launcher) = Programs.resolve(File(wine.prefix, "drive_c"), launcher.program)?.isFile == true

    /** Installs the launcher unless it is there. [installing] is told its name first. */
    fun ensure(context: Context, wine: Wine, kind: LauncherKind, installing: (String) -> Unit) {
        val launcher = of(kind) ?: return
        if (there(wine, launcher)) return
        installing(launcher.title)
        val setup = File(context.cacheDir, "launcher-setup.exe")
        try {
            fetch(launcher.address, setup)
            wine.stop()
            try {
                wine.run(LONGEST, Wine.windowsPath(setup), *launcher.arguments.toTypedArray())
            } catch (e: IOException) {
                // Whether it worked is told by what is there afterwards.
            }
            wine.settle(SETTLE)
            wine.stop()
        } finally {
            setup.delete()
        }
        if (!there(wine, launcher)) throw Explained(context.getString(R.string.error_launcher_install, launcher.title))
    }

    private fun fetch(address: String, into: File) {
        val connection = URL(address).openConnection() as HttpURLConnection
        try {
            connection.connectTimeout = 15_000
            connection.readTimeout = 30_000
            if (connection.responseCode != 200) throw IOException("HTTP ${connection.responseCode}")
            connection.inputStream.use { from -> into.outputStream().use { from.copyTo(it) } }
        } finally {
            connection.disconnect()
        }
    }

    private const val LONGEST = 900L
    private const val SETTLE = 120L
}
