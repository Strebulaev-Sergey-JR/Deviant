package app.gamedeck.play

import android.content.Context
import app.gamedeck.Games
import java.io.File

/**
 * Which anti-cheat a game carries. Such a program looks for what does not belong on a Windows PC,
 * and nothing here does, so the player is told before each start what may come of it.
 */
object AntiCheat {
    private fun listed(context: Context, appId: Int) = File(context.filesDir, "games/$appId.vac")

    /** Keeps what Steam says of the game: Valve's own anti-cheat leaves no file to find it by. */
    fun save(context: Context, appId: Int, valve: Boolean) {
        if (valve) listed(context, appId).writeText("") else listed(context, appId).delete()
    }

    fun forget(context: Context, appId: Int) {
        listed(context, appId).delete()
    }

    /** Its name, or null for a game without one. Reads the game's folders: not for the main thread. */
    fun found(context: Context, appId: Int): String? {
        if (listed(context, appId).isFile) return "Valve Anti-Cheat"
        return Games.folder(context, appId).walkTopDown().maxDepth(DEPTH).firstNotNullOfOrNull { named(it.name) }
    }

    fun named(file: String): String? {
        val name = file.lowercase()
        return KNOWN.firstOrNull { (start, _) -> name.startsWith(start) }?.second
    }

    private const val DEPTH = 6

    /** How the names of their files and folders begin. */
    private val KNOWN = listOf(
        "easyanticheat" to "Easy Anti-Cheat",
        "start_protected_game" to "Easy Anti-Cheat",
        "battleye" to "BattlEye",
        "beclient" to "BattlEye",
        "beservice" to "BattlEye",
        "eaanticheat" to "EA AntiCheat",
        "gameguard" to "nProtect GameGuard",
        "pbsvc" to "PunkBuster",
        "xigncode" to "XIGNCODE3",
        "x3.xem" to "XIGNCODE3",
        "equ8" to "EQU8",
        "anticheatexpert" to "Anti-Cheat Expert",
        "faceit" to "FACEIT",
        "mhyprot" to "HoYoKProtect",
        "randgrid.sys" to "RICOCHET",
    )
}
