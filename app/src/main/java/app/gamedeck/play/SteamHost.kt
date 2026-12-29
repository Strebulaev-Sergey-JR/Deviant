package app.gamedeck.play

import android.content.Context
import app.gamedeck.Session
import app.gamedeck.SessionStore
import app.gamedeck.Wine
import java.io.File
import java.io.IOException

/**
 * A trial, off unless the player turns it on for a game: Valve's client library, unchanged, hosted
 * by a small program of ours in place of steam.exe and its window, and signed in with the sign-in
 * made in the app. It does not fetch or send the saves in Steam's cloud.
 */
object SteamHost {
    private const val PROGRAM = "gamedeck-host.exe"
    private const val CLIENT = "drive_c/Program Files (x86)/Steam"
    private const val PLAN = "drive_c/gamedeck-play.txt"
    private const val SECRET = "drive_c/gamedeck-host-signin.txt"
    private const val LOG = "drive_c/gamedeck-host.log"
    private const val SIGN_IN_SECONDS = 90
    private const val LINES = 20

    /** Why a game that asks for this cannot have it, or null where it can. */
    fun whyNot(context: Context, wine: Wine) = when {
        // Valve's client brings this itself, at its first start.
        !File(wine.prefix, "$CLIENT/steamclient64.dll").isFile -> "Valve's client is not downloaded yet"
        SessionStore(context).load() == null -> "nobody is signed in"
        else -> null
    }

    /** What the last start wrote of it, for a report. To be called before every start. */
    fun clear(wine: Wine, why: String? = null) {
        val log = File(wine.prefix, LOG)
        log.delete()
        if (why != null) log.apply { parentFile?.mkdirs() }.writeText("not used: $why\n")
    }

    fun report(context: Context): List<String> {
        val log = File(context.filesDir, "wine/prefix/$LOG")
        if (!log.isFile) return emptyList()
        return log.useLines { lines -> lines.take(LINES).map { "  host: ${it.take(160)}" }.toList() }
    }

    /** Hosts the client, starts the game and stays until the game is over. */
    fun play(
        context: Context,
        wine: Wine,
        program: File,
        gameVariables: Map<String, String>,
        arguments: String,
        folder: File,
    ): List<String> {
        val session = SessionStore(context).load() ?: throw IOException("Nobody is signed in")
        SteamClient.state(wine).delete()
        clear(wine)
        val drive = File(wine.prefix, "drive_c")
        context.assets.open(PROGRAM).use { from -> File(drive, PROGRAM).outputStream().use(from::copyTo) }
        File(wine.prefix, SECRET).writeText(mixed(session))
        val plan = listOf(
            "client=${Wine.windowsPath(File(wine.prefix, CLIENT))}",
            "state=C:\\${SteamClient.state(wine).name}",
            "seconds=$SIGN_IN_SECONDS",
            "folder=${Wine.windowsPath(folder)}",
            "program=\"${Wine.windowsPath(program)}\" ${arguments.replace('\n', ' ')}",
        ) + gameVariables.map { "set ${it.key}=${it.value}" }
        File(wine.prefix, PLAN).writeText(plan.joinToString("\n", postfix = "\n"))
        return listOf("C:\\$PROGRAM")
    }

    /** Who signs in, readable only together with what the program finds in GAMEDECK_PAD. */
    private fun mixed(session: Session): String {
        val plain = "${session.account}\n${session.steamId}\n${session.refreshToken}".toByteArray()
        val pad = SteamSignIn.pad
        if (plain.size > pad.size) throw IOException("The sign-in is too long")
        return SteamSignIn.hex(ByteArray(plain.size) { (plain[it].toInt() xor pad[it].toInt()).toByte() })
    }
}
