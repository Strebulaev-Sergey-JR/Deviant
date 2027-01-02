package app.gamedeck.play

import android.util.Log
import app.gamedeck.Wine
import java.io.File
import java.io.IOException

/**
 * Runs what a game brings in "_CommonRedist", each installer once for all games: they share one
 * Windows, and many bring the same ones. [RedistRules] says which and how.
 */
object Redistributables {
    /** What has run, and what was begun: a start that was ended in the middle gets one more try. */
    private fun ledger(wine: Wine) = File(wine.prefix, ".redist")

    private fun noted(wine: Wine) = ledger(wine).takeIf { it.isFile }?.readLines().orEmpty()

    private fun note(wine: Wine, line: String) = ledger(wine).appendText("$line\n")

    /** The same installer of two games has the same name and size. */
    private fun key(file: File) = "${file.name.lowercase()} ${file.length()}"

    /** Notes that [file] has run, for those that Steam's install scripts start, see [InstallScripts]. */
    fun ran(wine: Wine, file: File) = note(wine, "done ${key(file)}")

    private fun files(folder: File): Map<String, File> {
        val common = folder.listFiles().orEmpty().firstOrNull { it.isDirectory && it.name.equals(FOLDER, ignoreCase = true) }
            ?: return emptyMap()
        return common.walkTopDown().maxDepth(DEPTH).filter { it.isFile }
            .associateBy { "${common.name}/${it.relativeTo(common).invariantSeparatorsPath}" }
    }

    /** What of the game's installers is not run, for a report. */
    fun left(folder: File): List<String> = RedistRules.plan(files(folder).keys.toList()).left

    /** Windows must be set up already; whatever runs in it is ended first. */
    fun run(wine: Wine, folder: File, installing: () -> Unit) {
        val files = files(folder)
        if (files.isEmpty()) return
        val noted = noted(wine)
        val due = RedistRules.plan(files.keys.toList()).run.filter { RedistRules.due(noted, key(files.getValue(it.path))) }
        if (due.isEmpty()) return
        installing()
        wine.stop()
        for (step in due) {
            val file = files.getValue(step.path)
            val key = key(file)
            note(wine, "begun $key")
            try {
                if (step.msi) {
                    wine.run(LONGEST, "C:\\windows\\system32\\msiexec.exe", "/i", Wine.windowsPath(file), *step.arguments.toTypedArray())
                } else {
                    wine.run(LONGEST, Wine.windowsPath(file), *step.arguments.toTypedArray())
                }
            } catch (e: IOException) {
                // Also what ends with "a newer one is there" or "restart the computer". Not tried again.
                Log.w("Deviant", "${file.name} ended with: ${e.message}")
            }
            note(wine, "done $key")
        }
        // An installer may hand over to another program and end before the work is done.
        wine.settle(SETTLE)
        wine.stop()
    }

    private const val FOLDER = "_commonredist"
    private const val DEPTH = 4
    private const val LONGEST = 300L
    private const val SETTLE = 120L
}
