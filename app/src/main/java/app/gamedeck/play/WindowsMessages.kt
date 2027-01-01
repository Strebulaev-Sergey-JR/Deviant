package app.gamedeck.play

import android.app.AlertDialog
import app.gamedeck.LogFile
import app.gamedeck.R
import app.gamedeck.stores.Secrets
import app.gamedeck.showFullscreen
import java.io.File

/**
 * A game that cannot go on often says so in a small Windows box with one button, in English, lost
 * under the controls. Wine writes the words of every such box into its log, asked to with "+msgbox":
 * from there they are said again by the app, with a way to report them and a way out.
 */
class WindowsMessages(private val log: File) {
    private var seen = log.length()
    private var told = false

    /** The words of the first box since the start, once. Not for the main thread. */
    fun news(): String? {
        if (told) return null
        val length = log.length()
        if (length == seen) return null
        // A little again, so that a line that was half written at the last look is read whole.
        val said = LogFile.end(log, 1 shl 16, from = (seen - 2048).coerceAtLeast(0))
        seen = length
        val words = BOX.find(said)?.groupValues?.get(1) ?: return null
        told = true
        return plain(words)
    }

    /** Wine writes what is not plain ASCII as a backslash and four hexadecimal digits. */
    private fun plain(words: String) = ESCAPE.replace(words) {
        val code = it.groupValues[1]
        when (code) {
            "n" -> "\n"
            "r" -> ""
            "t" -> " "
            else -> if (code.length == 4) code.toInt(16).toChar().toString() else code
        }
    }.trim()

    private companion object {
        val BOX = Regex("""trace:msgbox:\w+ L"((?:\\.|[^"\\\n])*)"""")
        val ESCAPE = Regex("""\\([0-9a-fA-F]{4}|.)""")
    }
}

/** The game goes on under this: not every box is the end of it. */
fun GameActivity.showWindowsMessage(words: String) {
    if (isFinishing || isDestroyed) return
    AlertDialog.Builder(this)
        .setTitle(R.string.game_says)
        .setMessage(Secrets.hide(words))
        .setPositiveButton(R.string.send_report) { _, _ -> sendReport(words) }
        .setNeutralButton(R.string.quit_game) { _, _ -> quit() }
        .setNegativeButton(R.string.resume_game, null)
        .showFullscreen(AlertDialog.BUTTON_NEUTRAL)
}
