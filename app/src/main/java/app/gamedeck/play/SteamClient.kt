package app.gamedeck.play

import android.content.Context
import app.gamedeck.R
import app.gamedeck.Wine
import java.io.File
import java.io.FileOutputStream
import java.io.IOException
import java.io.InputStream
import java.net.HttpURLConnection
import java.net.URL
import java.security.MessageDigest
import java.util.zip.ZipInputStream

/**
 * Valve's own Steam client for Windows, installed from Valve's servers into the same Windows folder
 * as the games. Games that talk to Steam get the real one, signed in by the player.
 */
object SteamClient {
    private const val SERVER = "https://client-update.steamstatic.com"
    private const val FOLDER = "drive_c/Program Files (x86)/Steam"
    private const val PATH = "C:\\Program Files (x86)\\Steam\\steam.exe"

    /**
     * Steam's built-in browser draws nothing under Wine in its usual form: it has to stay in one
     * process, without its sandbox and without the graphics card.
     */
    private val OPTIONS = listOf(
        "-no-cef-sandbox", "-cef-disable-sandbox", "-cef-single-process", "-cef-in-process-gpu",
        "-cef-disable-gpu", "-cef-disable-breakpad", "-no-shared-textures", "-noshaders",
        "-nocrashmonitor", "-disable-winh264", "-vrdisable",
    )

    fun installed(wine: Wine) = File(wine.prefix, FOLDER).list().orEmpty().any { it.equals("steam.exe", ignoreCase = true) }

    /**
     * Puts the first piece of the 64-bit client in place; started, it downloads the rest itself.
     * Valve's installer would give the 32-bit one here, because Wine on a phone reports an ARM
     * processor, and Valve no longer updates that one.
     */
    fun install(context: Context, wine: Wine, step: (String) -> Unit) {
        if (installed(wine)) return
        step(context.getString(R.string.step_steam_download))
        val manifest = read("$SERVER/steam_client_win64")
        // The package's own name and checksum are the last ones in its block, after those of its variants.
        val block = manifest.substringAfter("\"steam_win64\"", "")
        fun last(key: String) = Regex("\"$key\"\\s+\"([^\"]+)\"").findAll(block).lastOrNull()?.groupValues?.get(1)
            ?: throw IOException("Valve's list of Steam files has changed")
        val archive = File(context.cacheDir, "steam.zip")
        download("$SERVER/${last("file")}", archive)
        if (sha256(archive) != last("sha2")) throw IOException("The Steam download is damaged")
        step(context.getString(R.string.step_steam_install))
        unpack(archive, File(wine.prefix, FOLDER))
        archive.delete()
        if (!installed(wine)) throw IOException("Steam did not install")
    }

    /**
     * Whether a game has anything to say to Steam: it carries Valve's library for that, or its
     * program is wrapped in Valve's lock, which only a running Steam opens. Others start at once.
     */
    fun wanted(game: File): Boolean = game.walkTopDown().filter { it.isFile }.any { file ->
        val name = file.name.lowercase()
        name in LIBRARIES || (name.endsWith(".exe") && locked(file))
    }

    private val LIBRARIES = setOf("steam_api.dll", "steam_api64.dll", "steamclient.dll", "steamclient64.dll")

    /** The lock keeps itself in a part of the program named ".bind", listed in its first bytes. */
    private fun locked(program: File): Boolean = try {
        program.inputStream().use { input ->
            val head = ByteArray(4096)
            val count = input.read(head)
            count > 0 && ".bind" in String(head, 0, count, Charsets.ISO_8859_1)
        }
    } catch (e: IOException) {
        false
    }

    /** The client with its own window, for signing in and for the store. */
    fun open(): List<String> = listOf(PATH) + OPTIONS

    /** How long to wait for a client that says nothing before the game starts without one. */
    private const val SIGN_IN_SECONDS = 120
    private const val WAITER = "gamedeck-wait.exe"

    /**
     * How far [play] is: "starting" and "updating 40" while the client gets ready, then "signed",
     * "asks" for a client with nobody to sign in, or "alone" for one that never answered.
     */
    fun state(wine: Wine) = File(wine.prefix, "drive_c/gamedeck-steam.txt")

    /** Starts Steam, waits until somebody is signed in, runs the game and closes Steam after it. */
    fun play(
        context: Context,
        wine: Wine,
        program: File,
        gameVariables: Map<String, String>,
        arguments: String,
        folder: File,
    ): List<String> {
        val waiter = File(wine.prefix, "drive_c/$WAITER")
        context.assets.open(WAITER).use { from -> waiter.outputStream().use(from::copyTo) }
        val script = File(wine.prefix, "drive_c/gamedeck-play.bat")
        state(wine).delete()
        val state = "C:\\${state(wine).name}"
        val logs = PATH.substringBeforeLast('\\') + "\\logs"
        // Percent signs would be read as variables.
        fun plain(text: String) = text.replace("%", "%%")
        script.writeText(
            listOf(
                "@echo off",
                "chcp 65001 >nul",
                "echo Starting Steam...",
                // A client that was closed from outside leaves its last user written down, which would
                // pass for being signed in before the new one has so much as started.
                "reg add \"HKCU\\Software\\Valve\\Steam\\ActiveProcess\" /v ActiveUser /t REG_DWORD /d 0 /f >nul",
                "start \"\" \"$PATH\" ${OPTIONS.joinToString(" ")} -silent",
                // A client that nobody has signed in to, or that has died, never says it is ready.
                "C:\\$WAITER \"$logs\" $state $SIGN_IN_SECONDS",
                "if errorlevel 2 goto asks",
                "if errorlevel 1 goto alone",
                "set signed=1",
                "echo signed>$state",
                "goto game",
                ":asks",
                "echo asks>$state",
                "goto without",
                ":alone",
                "echo alone>$state",
                ":without",
                "echo Steam did not sign in, starting the game without it...",
                // It would only take memory from the game.
                "taskkill /f /im steam.exe >nul 2>&1",
                "taskkill /f /im steamwebhelper.exe >nul 2>&1",
                ":game",
                *gameVariables.map { "set ${it.key}=${it.value}" }.toTypedArray(),
                "cd /d \"${plain(Wine.windowsPath(folder))}\"",
                "start \"\" /wait \"${plain(Wine.windowsPath(program))}\" ${plain(arguments)}",
                "if defined signed \"$PATH\" -shutdown",
            ).joinToString("\r\n", postfix = "\r\n"),
        )
        return listOf("cmd.exe", "/c", "C:\\gamedeck-play.bat")
    }

    private fun <T> fetch(address: String, use: (InputStream) -> T): T {
        val connection = URL(address).openConnection() as HttpURLConnection
        try {
            connection.connectTimeout = 15_000
            connection.readTimeout = 30_000
            if (connection.responseCode != 200) throw IOException("HTTP ${connection.responseCode}")
            return connection.inputStream.use(use)
        } finally {
            connection.disconnect()
        }
    }

    private fun read(address: String) = fetch(address) { it.readBytes().decodeToString() }

    private fun download(address: String, target: File) {
        fetch(address) { input -> FileOutputStream(target).use { input.copyTo(it) } }
    }

    private fun sha256(file: File): String {
        val digest = MessageDigest.getInstance("SHA-256")
        file.inputStream().use { input ->
            val buffer = ByteArray(1 shl 16)
            while (true) {
                val read = input.read(buffer)
                if (read < 0) break
                digest.update(buffer, 0, read)
            }
        }
        return digest.digest().joinToString("") { "%02x".format(it) }
    }

    /** Valve puts a signature of its own in front of the zip, which Android's reader will not look past. */
    private fun skipToZip(input: InputStream) {
        input.mark(1024)
        val head = ByteArray(1024)
        val length = input.read(head)
        val start = (0..length - 4).firstOrNull {
            head[it] == 'P'.code.toByte() && head[it + 1] == 'K'.code.toByte() && head[it + 2] == 3.toByte() && head[it + 3] == 4.toByte()
        } ?: throw IOException("The Steam download is not an archive")
        input.reset()
        for (i in 0 until start) input.read()
    }

    private fun unpack(archive: File, folder: File) {
        val input = archive.inputStream().buffered()
        skipToZip(input)
        ZipInputStream(input).use { zip ->
            while (true) {
                val entry = zip.nextEntry ?: break
                val file = File(folder, entry.name.replace('\\', '/'))
                if (!file.canonicalPath.startsWith(folder.canonicalPath + "/")) throw IOException("Bad path ${entry.name}")
                if (entry.isDirectory) {
                    file.mkdirs()
                } else {
                    file.parentFile?.mkdirs()
                    FileOutputStream(file).use { zip.copyTo(it) }
                }
            }
        }
    }
}
