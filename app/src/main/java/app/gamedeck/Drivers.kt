package app.gamedeck

import android.content.Context
import java.io.File
import java.io.IOException
import java.util.concurrent.TimeUnit

/**
 * Times what games draw most, with the runtime's driver for Adreno chips and with the phone's own,
 * so that a report says which of them is faster at what.
 */
object Drivers {
    /** Seconds. */
    private const val LONGEST = 60L

    /** Not for the main thread, and not while a game runs: both would only be in each other's way. */
    fun time(context: Context, show: (String) -> Unit) {
        if (!Phone.adreno) return
        val libraries = File(WindowsRuntime.folder(context), "lib")
        show("The runtime's driver: " + run(context, libraries, "-d", File(libraries, "libvulkan_freedreno.so").path))
        show("The phone's own driver: " + run(context, libraries))
    }

    private fun run(context: Context, libraries: File, vararg driver: String): String = try {
        val program = File(context.applicationInfo.nativeLibraryDir, "libgamedeck_passes.so").path
        // Into a file, as what is still in a pipe goes with a program that has to be stopped.
        val file = File(context.cacheDir, "drivers.txt")
        val process = ProcessBuilder(listOf("/system/bin/linker64", program) + driver).redirectErrorStream(true).redirectOutput(file)
            .apply { environment()["LD_LIBRARY_PATH"] = libraries.path }.start()
        val ended = process.waitFor(LONGEST, TimeUnit.SECONDS)
        if (!ended) process.destroyForcibly().waitFor()
        val said = file.readText().trim()
        when {
            !ended -> "$said\n  no more after $LONGEST seconds"
            process.exitValue() != 0 -> "$said\n  ended with ${process.exitValue()}"
            else -> said
        }.trim().replace("\n", "\n  ")
    } catch (e: IOException) {
        e.message ?: e.toString()
    }
}
