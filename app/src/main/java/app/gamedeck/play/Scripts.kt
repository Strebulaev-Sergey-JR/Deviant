package app.gamedeck.play

import java.io.File
import java.io.IOException
import java.io.RandomAccessFile

/**
 * What a game made with Unity has in C#: the [engine] that it brings along to run it, the folder of
 * its [code], and the [player] that asks the engine for everything. [x86] is for a game of 32 bits.
 * Games of Unity before 2018 mostly bring an older engine, whose file has the name [OLDER].
 */
class Scripts(val name: String, val engine: File, val code: File, val player: File, val x86: Boolean) {
    companion object {
        /** The same file name as our own engine has, see native/clr. */
        const val ENGINE = "mono-2.0-bdwgc.dll"

        /** The name that the players of older versions load. Ours stands for that one as well. */
        const val OLDER = "mono.dll"

        /** What a file for 64-bit PCs says of itself. */
        private const val AMD64 = 0x8664

        /** And what one for 32-bit PCs says. */
        private const val I386 = 0x14C

        /** How many lines of a verdict are told, and how much of each. */
        private const val LINES = 40
        private const val LENGTH = 300

        /** The second line of a verdict without an end. What follows is where it was, and why it ended there if it knew. */
        private const val STOPPED = "not finished: "

        /** The last line, on what was done for it. */
        private val DONE = Regex("""^\d+ methods, """)

        /** Null for a game without C#, for one whose C# was made into the processor's language ahead, and for one whose engine ours does not stand for. */
        fun of(program: File): Scripts? {
            val folder = program.parentFile ?: return null
            val data = Unity.find(folder, program.nameWithoutExtension + "_Data") ?: return null
            val code = Unity.find(data, "Managed")?.takeIf { it.isDirectory } ?: return null
            // A game that has both kinds is run with the newer one.
            val engine = engine(folder, data, "MonoBleedingEdge", ENGINE) ?: engine(folder, data, "Mono", OLDER) ?: return null
            val machine = machine(engine)
            if (machine != AMD64 && machine != I386) return null
            // In older ones the player is the program itself.
            return Scripts(program.nameWithoutExtension, engine, code, Unity.find(folder, "UnityPlayer.dll") ?: program, machine == I386)
        }

        private fun engine(folder: File, data: File, place: String, name: String) =
            listOf(folder, data).firstNotNullOfOrNull { Unity.find(it, place) }
                ?.walkTopDown()?.maxDepth(3)?.firstOrNull { it.name.equals(name, ignoreCase = true) }

        /** Whether a game brings an engine for C# that [of] is not for, another Mono or .NET: it must not run with that one. */
        fun foreign(program: File): Boolean {
            val folder = program.parentFile ?: return false
            // .NET of its own.
            if (Unity.find(folder, "coreclr.dll") != null) return true
            val data = Unity.find(folder, program.nameWithoutExtension + "_Data") ?: return false
            return Unity.find(data, "Managed")?.isDirectory == true && of(program) == null
        }

        /** Whether a program is the player of a game made with Unity, which has its data beside it. */
        fun unity(program: File) = program.parentFile?.let { Unity.find(it, program.nameWithoutExtension + "_Data") } != null

        /** Whether a [verdict] is of a check that did not get to its end. */
        fun unfinished(verdict: List<String>) = verdict.getOrNull(1)?.startsWith(STOPPED) == true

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
         * numbers of native/clr/prepare/main.cpp, or with null when it had to be stopped. Until a check is
         * done its verdict is a no that says how far it got. That is nothing against the game, and
         * [unfinished] is said in its place.
         */
        fun told(ended: Int?, verdict: List<String>, unfinished: String): String {
            val stopped = verdict.getOrNull(1)?.takeIf { it.startsWith(STOPPED) }?.let { "stopped at " + it.removePrefix(STOPPED) }
            val answer = when (ended) {
                0, 1 -> if (stopped != null) unfinished else verdict.firstOrNull() ?: "no answer, it ended with $ended"
                2 -> "no answer, it was called wrongly"
                // Also how a program ends that gives up, which by then has said how far it got.
                3 -> if (verdict.isEmpty()) "no answer, our engine was not loaded" else "$unfinished\n  it broke off with $ended"
                4 -> "no answer, the game's own engine was loaded"
                100 -> "$unfinished\n  it took too long"
                null -> "$unfinished\n  it did not come to an end"
                else -> "$unfinished\n  it broke off with $ended"
            }
            val done = verdict.lastOrNull()?.takeIf(DONE::containsMatchIn)
            val reasons = listOfNotNull(stopped) + verdict.drop(if (stopped == null) 1 else 2).dropLast(if (done == null) 0 else 1)
            val more = reasons.size - LINES
            return (listOf(answer) + reasons.take(LINES) + listOfNotNull(if (more > 0) "and $more more" else null, done))
                .joinToString("\n  ") { it.take(LENGTH) }
        }
    }
}
