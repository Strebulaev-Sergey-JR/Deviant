package app.gamedeck.play

import app.gamedeck.Wine
import java.io.File
import java.io.FileOutputStream
import java.io.IOException
import java.net.HttpURLConnection
import java.net.URL
import java.nio.file.Files
import java.nio.file.LinkOption
import java.nio.file.Paths
import java.util.concurrent.TimeUnit

/**
 * Valve's own Steam client for Windows, installed from Valve's servers into the same Windows folder
 * as the games. Games that talk to Steam get the real one, signed in by the player.
 */
object SteamClient {
    private const val INSTALLER = "https://cdn.akamai.steamstatic.com/client/installer/SteamSetup.exe"
    private const val FOLDER = "drive_c/Program Files (x86)/Steam"
    private const val PATH = "C:\\Program Files (x86)\\Steam\\steam.exe"

    // The built-in browser's sandbox does not work under Wine.
    private const val OPTIONS = "-no-cef-sandbox"

    fun installed(wine: Wine) = File(wine.prefix, FOLDER).list().orEmpty().any { it.equals("steam.exe", ignoreCase = true) }

    fun install(wine: Wine, cache: File, step: (String) -> Unit) {
        if (!installed(wine)) installFromValve(wine, cache, step)
        pointAtBrowser(File(wine.prefix, FOLDER))
    }

    /**
     * Steam sees an ARM processor, takes it for 32-bit Windows and looks for its built-in browser in
     * the folder that used to hold the 32-bit one. Valve only ships the 64-bit one now, so that name
     * is made to lead to it. The link may be made before Steam has downloaded the browser.
     */
    private fun pointAtBrowser(steam: File) {
        val cef = File(steam, "bin/cef")
        cef.mkdirs()
        val expected = File(cef, "cef.win7").toPath()
        if (Files.exists(expected, LinkOption.NOFOLLOW_LINKS)) return
        Files.createSymbolicLink(expected, Paths.get("cef.win7x64"))
    }

    private fun installFromValve(wine: Wine, cache: File, step: (String) -> Unit) {
        val setup = File(cache, "SteamSetup.exe")
        step("Downloading Steam from Valve")
        download(setup)
        step("Installing Steam")
        runInstaller(wine, setup)
        setup.delete()
        if (!installed(wine)) throw IOException("Steam did not install")
    }

    /**
     * The installer puts the client in place and then registers a Windows service, which under Wine
     * never finishes. Steam runs without it, so the installer gets a little longer and is ended.
     */
    private fun runInstaller(wine: Wine, setup: File) {
        val installer = wine.begin(Wine.windowsPath(setup), "/S")
        var inPlace = 0
        for (second in 0 until 900) {
            if (installer.waitFor(1, TimeUnit.SECONDS)) break
            if (installed(wine) && ++inPlace > 30) break
        }
        installer.destroy()
        wine.stop()
    }

    /** The client with its own window, for signing in and for the store. */
    fun open(): List<String> = listOf(PATH, OPTIONS)

    /** Starts Steam, waits until somebody is signed in, runs the game and closes Steam after it. */
    fun play(wine: Wine, program: File, arguments: String, folder: File): List<String> {
        val script = File(wine.prefix, "drive_c/gamedeck-play.bat")
        // Percent signs would be read as variables.
        fun plain(text: String) = text.replace("%", "%%")
        script.writeText(
            listOf(
                "@echo off",
                "chcp 65001 >nul",
                "start \"\" \"$PATH\" $OPTIONS -silent",
                ":wait",
                "ping -n 2 127.0.0.1 >nul",
                "reg query \"HKCU\\Software\\Valve\\Steam\\ActiveProcess\" /v ActiveUser 2>nul | find \"0x\" >nul || goto wait",
                "reg query \"HKCU\\Software\\Valve\\Steam\\ActiveProcess\" /v ActiveUser | find \"0x0\" >nul && goto wait",
                "cd /d \"${plain(Wine.windowsPath(folder))}\"",
                "start \"\" /wait \"${plain(Wine.windowsPath(program))}\" ${plain(arguments)}",
                "\"$PATH\" -shutdown",
            ).joinToString("\r\n", postfix = "\r\n"),
        )
        return listOf("cmd.exe", "/c", "C:\\gamedeck-play.bat")
    }

    private fun download(target: File) {
        val connection = URL(INSTALLER).openConnection() as HttpURLConnection
        try {
            connection.connectTimeout = 15_000
            connection.readTimeout = 30_000
            if (connection.responseCode != 200) throw IOException("HTTP ${connection.responseCode}")
            connection.inputStream.use { input -> FileOutputStream(target).use { input.copyTo(it) } }
        } finally {
            connection.disconnect()
        }
    }
}
