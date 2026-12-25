package app.gamedeck.play

import android.system.ErrnoException
import android.system.Os
import android.util.Log
import java.io.File
import java.io.IOException

/** The Windows programs alive now: they are the processes started with a Windows folder. */
object WinePrograms {
    /** What native/rest listens for. */
    private const val SIGNAL_REST = 55

    /** Asks every program, or only [these], to move its memory out of the way. */
    fun rest(these: Set<Int>? = null) = signal(SIGNAL_REST, listening = true, only = these)

    /** [listening] leaves out programs that have no answer to [signal], which would end them. */
    fun signal(signal: Int, except: Set<Int> = emptySet(), listening: Boolean = false, only: Set<Int>? = null) {
        for (entry in File("/proc").list().orEmpty()) {
            val pid = entry.toIntOrNull() ?: continue
            if (pid == android.os.Process.myPid() || pid in except || only != null && pid !in only) continue
            val environment = try {
                File("/proc/$pid/environ").readText()
            } catch (e: IOException) {
                continue
            }
            if ("WINEPREFIX=" !in environment || listening && !catches(pid, signal)) continue
            try {
                Os.kill(pid, signal)
            } catch (e: ErrnoException) {
                Log.w("Deviant", "cannot signal $pid")
            }
        }
    }

    private fun catches(pid: Int, signal: Int): Boolean = try {
        val caught = File("/proc/$pid/status").readLines().first { it.startsWith("SigCgt:") }.substringAfter(':').trim()
        java.lang.Long.parseUnsignedLong(caught, 16) shr (signal - 1) and 1L == 1L
    } catch (e: Exception) {
        false
    }
}
