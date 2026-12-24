package app.gamedeck.play

import android.system.ErrnoException
import android.system.Os
import android.util.Log
import java.io.File
import java.io.IOException

/** The Windows programs alive now: they are the processes started with a Windows folder. */
object WinePrograms {
    fun signal(signal: Int, except: Set<Int> = emptySet()) {
        for (entry in File("/proc").list().orEmpty()) {
            val pid = entry.toIntOrNull() ?: continue
            if (pid == android.os.Process.myPid() || pid in except) continue
            val environment = try {
                File("/proc/$pid/environ").readText()
            } catch (e: IOException) {
                continue
            }
            if ("WINEPREFIX=" !in environment) continue
            try {
                Os.kill(pid, signal)
            } catch (e: ErrnoException) {
                Log.w("GameDeck", "cannot signal $pid")
            }
        }
    }
}
