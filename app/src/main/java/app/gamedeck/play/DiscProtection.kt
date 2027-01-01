package app.gamedeck.play

import java.io.File

/**
 * Copy protections of games sold on discs that need a driver in the heart of Windows, which is not
 * here. The app says so before the start; it does nothing to get around them.
 */
object DiscProtection {
    /** Its name by the name of a file of the game, or null. */
    fun named(file: String): String? {
        val name = file.lowercase()
        return when {
            name == "secdrv.sys" || name == "drvmgt.dll" -> "SafeDisc"
            name.startsWith("sfdrv") && name.endsWith(".sys") -> "StarForce"
            name == "atksgt.sys" || name == "lirsgt.sys" -> "TAGES"
            else -> null
        }
    }

    /** And by what a program of the game itself is made of. */
    fun inside(program: File): String? {
        val sections = Pe.of(program)?.sections ?: return null
        return when {
            sections.any { it == ".securom" } -> "SecuROM"
            sections.any { it.startsWith(".sforce") } -> "StarForce"
            sections.any { it == "stxt774" || it == "stxt371" } -> "SafeDisc"
            else -> null
        }
    }
}
