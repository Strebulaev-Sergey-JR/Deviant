package app.gamedeck.play

import java.io.File
import java.io.IOException
import java.io.RandomAccessFile

/**
 * What a game made with Unity has in C#: the [engine] that it brings along to run it, the folder of
 * its [code], and the [player] that asks the engine for everything.
 */
class Scripts(val name: String, val engine: File, val code: File, val player: File) {
    companion object {
        /** The same file name as our own engine has, see native/clr. */
        const val ENGINE = "mono-2.0-bdwgc.dll"

        /** What a file for 64-bit PCs says of itself. */
        private const val AMD64 = 0x8664

        /** How many lines of a verdict are told, and how much of each. */
        private const val LINES = 40
        private const val LENGTH = 300

        /** The last line, on what was done for it. */
        private val DONE = Regex("""^\d+ methods, """)

        /** Null for a game without C#, for one whose C# was made into the processor's language ahead, and for one of 32 bits. */
        fun of(program: File): Scripts? {
            val folder = program.parentFile ?: return null
            val data = Unity.find(folder, program.nameWithoutExtension + "_Data") ?: return null
            val code = Unity.find(data, "Managed")?.takeIf { it.isDirectory } ?: return null
            val engine = listOf(folder, data).firstNotNullOfOrNull { Unity.find(it, "MonoBleedingEdge") }
                ?.walkTopDown()?.maxDepth(3)?.firstOrNull { it.name.equals(ENGINE, ignoreCase = true) } ?: return null
            if (machine(engine) != AMD64) return null
            // In older ones the player is the program itself.
            return Scripts(program.nameWithoutExtension, engine, code, Unity.find(folder, "UnityPlayer.dll") ?: program)
        }

        private fun machine(library: File): Int = try {
            RandomAccessFile(library, "r").use { file ->
                fun two() = file.read() or (file.read() shl 8)
                file.seek(0x3C)
                file.seek((two() or (two() shl 16)) + 4L)
                two()
            }
        } catch (e: IOException) {
            0
        }

        /**
         * What a report says of a [verdict], and of the check that wrote it, which [ended] with one of the
         * numbers of native/clr/prepare/main.cpp. Null when it had to be stopped.
         */
        fun told(ended: Int?, verdict: List<String>): String {
            val answer = when (ended) {
                0, 1 -> verdict.firstOrNull() ?: "no answer, it ended with $ended"
                2 -> "no answer, it was called wrongly"
                3 -> "no answer, our engine was not loaded"
                4 -> "no answer, the game's own engine was loaded"
                5 -> "no, it took too long"
                null -> "no, it did not come to an end"
                else -> "no, it broke off with $ended"
            }
            val done = verdict.lastOrNull()?.takeIf(DONE::containsMatchIn)
            val reasons = verdict.drop(1).dropLast(if (done == null) 0 else 1)
            val more = reasons.size - LINES
            return (listOf(answer) + reasons.take(LINES) + listOfNotNull(if (more > 0) "and $more more" else null, done))
                .joinToString("\n  ") { it.take(LENGTH) }
        }
    }
}
