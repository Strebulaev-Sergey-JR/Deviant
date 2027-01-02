package app.gamedeck.play

import java.io.File
import java.io.IOException

/**
 * What a run asked Windows for and did not get, by name, out of Wine's log. It tells a report apart
 * from "the game does not start".
 */
object Missing {
    private const val EACH = 4

    private class Sort(val title: String, val said: Regex, val words: (MatchResult) -> String)

    /** The last part of a Windows path as Wine writes it, with its backslashes doubled. */
    private fun name(path: String) = path.substringAfterLast('\\')

    private val SORTS = listOf(
        Sort("library", Regex("""err:module:import_dll Library (\S+) \(which is needed by L?"([^"]+)"\) not found""")) {
            "${it.groupValues[1]}, needed by ${name(it.groupValues[2])}"
        },
        Sort("library that would not load", Regex("""err:module:import_dll Loading library (\S+) \(which is needed by L?"([^"]+)"\) failed \(error (\w+)\)""")) {
            "${it.groupValues[1]}, needed by ${name(it.groupValues[2])}, error ${it.groupValues[3]}"
        },
        Sort("library that would not start", Regex("""err:module:\w+ "([^"]+)" failed to initialize""")) { it.groupValues[1] },
        Sort("function", Regex("""unimplemented function (\S+?), aborting""")) { it.groupValues[1] },
        Sort("function", Regex("""function not found for forward '([^']+)'""")) { it.groupValues[1] },
        Sort("COM class", Regex("""(?:class|for class) (\{[0-9a-fA-F-]{36}\}) not registered""")) { it.groupValues[1] },
        Sort("file", Regex("""wine: (?:cannot find|failed to open) L?"([^"]+)"""")) { name(it.groupValues[1]) },
        Sort("video or sound decoder", Regex("""(?:[Mm]issing (?:decoder|plugin|plug-in)|[Nn]o decoder available for)(?: for)?:? *(.+)""")) {
            it.groupValues[1].trim().take(120)
        },
    )

    /** One line for each thing that was missing, the first few of each sort. */
    fun of(lines: Sequence<String>): List<String> {
        val found = LinkedHashMap<String, LinkedHashSet<String>>()
        for (line in lines) {
            for (sort in SORTS) {
                val match = sort.said.find(line) ?: continue
                val all = found.getOrPut(sort.title) { LinkedHashSet() }
                if (all.size < EACH) all += sort.words(match)
                break
            }
        }
        return found.flatMap { (title, all) -> all.map { "  $title: $it" } }
    }

    fun of(log: File): List<String> = try {
        log.useLines { of(it) }
    } catch (e: IOException) {
        emptyList()
    }
}
