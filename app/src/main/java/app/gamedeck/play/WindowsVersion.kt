package app.gamedeck.play

import app.gamedeck.Registry
import app.gamedeck.Wine
import java.io.File

/** Tells one program that it runs on Windows 7, which some that are old do not start without. */
object WindowsVersion {
    private fun mark(wine: Wine, program: String) = File(wine.prefix, ".older-${program.lowercase()}")

    /** Windows is ended if its registry has to change, and nothing is written where nothing does. */
    fun set(wine: Wine, program: String, older: Boolean) {
        val mark = mark(wine, program)
        if (older == mark.isFile) return
        wine.stop()
        val key = "Software\\Wine\\AppDefaults\\$program"
        Registry(File(wine.prefix, "user.reg")).apply {
            if (older) set(key, "Version", "win7") else clear(key, "Version")
            save()
        }
        if (older) mark.writeText("") else mark.delete()
    }
}
