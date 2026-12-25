import app.gamedeck.play.Own
import app.gamedeck.play.Own.DIRECT3D
import app.gamedeck.play.Own.STEAM
import app.gamedeck.play.Own.TRANSLATOR
import app.gamedeck.play.Suspects
import kotlin.system.exitProcess

private var failed = 0

private fun <T> same(what: String, found: T, wanted: T) {
    if (found == wanted) return
    failed++
    println("wrong: $what is $found, not $wanted")
}

/** Starts a game that cannot do with [bad] until nothing changes any more. Gives what was left out each time. */
private fun starts(bad: Set<Own>, offered: Set<Own> = Own.entries.toSet(), together: Boolean = false): Pair<List<Set<Own>>, Suspects> {
    var known = Suspects()
    val all = ArrayList<Set<Own>>()
    repeat(8) {
        all += known.without
        val took = offered - known.without
        val fails = if (together) took.containsAll(bad) else took.any { it in bad }
        if (known.suspected(took).isNotEmpty()) known = if (fails) known.failed(took) else known.good(took)
    }
    return all to known
}

private fun suspects() {
    val none = emptySet<Own>()
    same("a game that goes well", starts(none), List(8) { none } to Suspects(cleared = Own.entries.toSet()))
    for ((turn, one) in Own.entries.withIndex()) {
        val (all, known) = starts(setOf(one))
        same("what is left out for $one", all, List(turn + 1) { if (it == 0) none else setOf(Own.entries[it - 1]) } + List(7 - turn) { setOf(one) })
        same("who is at fault", known.guilty, setOf(one))
        same("who is not", known.cleared, Own.entries.toSet() - one)
    }
    // Neither alone is all of it, so the game is started without any of them in the end.
    val (two, _) = starts(setOf(DIRECT3D, STEAM))
    same("two at fault", two.take(5), listOf(none, setOf(DIRECT3D), setOf(TRANSLATOR), setOf(STEAM), Own.entries.toSet()))
    same("two at fault later", two.last(), Own.entries.toSet())
    same("two that only fail together", starts(setOf(DIRECT3D, STEAM), together = true).first.last(), setOf(DIRECT3D))
    // What the player has chosen or the phone does not have is not in the run, and not doubted.
    same("without the first", starts(setOf(STEAM), setOf(TRANSLATOR, STEAM)).first.take(3), listOf(none, setOf(TRANSLATOR), setOf(STEAM)))
    same("nothing of ours", Suspects().failed(none), Suspects())

    // The light Steam takes part only later: what is known of the others stays.
    val before = Suspects().failed(setOf(DIRECT3D, TRANSLATOR)).good(setOf(TRANSLATOR))
    same("known before", before.without, setOf(DIRECT3D))
    same("the new one", before.failed(setOf(TRANSLATOR, STEAM)).without, setOf(DIRECT3D, STEAM))

    val all = Own.entries.toSet()
    same("one short run", Suspects().short(all).without, none)
    same("two of them", Suspects().short(all).short(all), Suspects(out = setOf(DIRECT3D)))
    same("a longer one between them", Suspects().short(all).calm().short(all).without, none)
    // One start that came to nothing never takes two parts away.
    same("one after a short one", Suspects().short(all).failed(all).without, setOf(DIRECT3D))
}

/** What the app decides by itself and needs no phone for. */
fun main() {
    suspects()
    println(if (failed == 0) "all right" else "$failed wrong")
    exitProcess(if (failed == 0) 0 else 1)
}
