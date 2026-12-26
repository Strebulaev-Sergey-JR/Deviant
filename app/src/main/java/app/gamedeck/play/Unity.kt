package app.gamedeck.play

import java.io.File
import java.io.IOException

/**
 * What games made with the Unity engine are told at their start, so that they do better on a phone.
 * It is only added to what the game or the player says, and never takes the place of any of that.
 */
object Unity {
    private const val WORKERS = "job-worker-count"
    private const val CLEANING = "gc-max-time-slice"

    /** The engine's version stands in plain letters near the beginning of the first file that it reads. */
    private val VERSION = Regex("""(\d{1,4})\.(\d{1,2})\.\d{1,3}[abfpx]\d""")
    private val FIRST = listOf("globalgamemanagers", "data.unity3d", "mainData")
    private const val BEGINNING = 128

    /**
     * What to start [program] with, where it has been [given] some already. [fast] is how many fast
     * cores the phone has. The engine writes down what it does, which takes time from the game, so it
     * does that only if the last start came to nothing and somebody may want to know why: not when [quiet].
     */
    fun arguments(program: File, given: String, fast: Int, quiet: Boolean): String {
        val folder = program.parentFile ?: return given
        // The engine finds its files by this name, so whatever has none is not made with it.
        val data = find(folder, program.nameWithoutExtension + "_Data") ?: return given
        val version = version(data) ?: return given
        val said = given.split(' ').filter { it.startsWith("-") }.map(::name)
        val settled = said + settled(data)
        val more = buildList {
            if (quiet && "nolog" !in said && "logfile" !in said) add("-nolog")
            // One thread draws. More than four only wait for each other.
            if (version >= 2019_03 && WORKERS !in settled) add("-$WORKERS ${(fast - 1).coerceIn(2, 4)}")
            // Clears away what the game no longer needs a little at a time, instead of all at once
            // while the picture stands still.
            if (version >= 2019_01 && CLEANING !in settled && mono(folder, data)) add("-$CLEANING 3")
        }
        return (listOf(given) + more).filter { it.isNotEmpty() }.joinToString(" ")
    }

    private fun name(argument: String) = argument.trimStart('-').substringBefore('=').lowercase()

    /** What lies in [folder] by this name, however the case of its letters differs. */
    fun find(folder: File, name: String) = folder.listFiles()?.firstOrNull { it.name.equals(name, ignoreCase = true) }

    /** 2019.4 is 201904. */
    private fun version(data: File): Int? = FIRST.firstNotNullOfOrNull { first ->
        try {
            val start = ByteArray(BEGINNING)
            val count = find(data, first)?.inputStream()?.use { it.read(start) } ?: 0
            VERSION.find(String(start, 0, maxOf(count, 0), Charsets.ISO_8859_1))
        } catch (e: IOException) {
            null
        }
    }?.let { it.groupValues[1].toInt() * 100 + it.groupValues[2].toInt() }

    /** What the game's makers have settled themselves. */
    private fun settled(data: File): List<String> = try {
        find(data, "boot.config")?.readLines().orEmpty().map { name(it.trim()) }
    } catch (e: IOException) {
        emptyList()
    }

    /** The other kind is made into the phone's language ahead, and does this in its own way. */
    private fun mono(folder: File, data: File) =
        find(folder, "GameAssembly.dll") == null && (find(folder, "MonoBleedingEdge") ?: find(data, "MonoBleedingEdge")) != null
}
