package app.gamedeck.play

import android.system.ErrnoException
import android.system.Os
import android.util.Log
import java.io.File
import java.io.IOException

/** A running Windows program, by the path Windows knows it under. */
class WineProgram(val pid: Int, val path: String) {
    val name = path.substringAfterLast('\\').substringAfterLast('/')
}

/** The Windows programs alive now: they are the processes started with a Windows folder. */
object WinePrograms {
    private var known = emptyMap<Int, WineProgram>()

    /**
     * Those that run a program of their own by now. Whoever looks at them every few seconds shares
     * one look: a program keeps its name, so only new ones are asked for it.
     */
    @Synchronized
    fun alive(): List<WineProgram> {
        val now = HashMap<Int, WineProgram>()
        for (entry in File("/proc").list().orEmpty()) {
            val pid = entry.toIntOrNull() ?: continue
            now[pid] = known[pid] ?: named(pid) ?: continue
        }
        known = now
        return now.values.toList()
    }

    private fun named(pid: Int): WineProgram? = try {
        File("/proc/$pid/cmdline").readText().split('\u0000').firstOrNull { it.endsWith(".exe", ignoreCase = true) }
            ?.let { WineProgram(pid, it) }
    } catch (e: IOException) {
        null
    }

    /** Whether a program of an installer still runs: any that is not Windows' own. */
    fun installing(): Boolean = File("/proc").list().orEmpty().filter { it.toIntOrNull() != null }.any { entry ->
        val words = try {
            File("/proc/$entry/cmdline").readText().split('\u0000')
        } catch (e: IOException) {
            return@any false
        }
        val program = words.firstOrNull { it.getOrNull(1) == ':' && it.getOrNull(2) == '\\' } ?: return@any false
        // What an .msi says is done by Windows' own program, told to install.
        !program.startsWith("C:\\windows\\", ignoreCase = true) ||
            program.endsWith("msiexec.exe", ignoreCase = true) && "/i" in words
    }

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
