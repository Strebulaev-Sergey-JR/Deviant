package app.gamedeck.play

/**
 * How the buttons on the screen were pressed, for the report. A phone that is not sure of a finger near
 * its edge tells of it late, and what comes then is a press that is let go of right after it began.
 */
class Presses(private val names: List<String>) {
    /** How many presses were held how long, for each button that was pressed at all. */
    private val held = arrayOfNulls<IntArray>(names.size)
    private val shortest = LongArray(names.size) { Long.MAX_VALUE }
    private val nearEdge = IntArray(names.size)
    private var takenAway = 0
    private var news = false

    @Synchronized
    fun add(button: Int, milliseconds: Long, nearEdge: Boolean) {
        val all = held[button] ?: IntArray(STEPS).also { held[button] = it }
        all[(milliseconds / STEP).coerceIn(0, STEPS - 1L).toInt()]++
        shortest[button] = minOf(shortest[button], milliseconds)
        if (nearEdge) this.nearEdge[button]++
        news = true
    }

    /** Android took the fingers for something of its own. */
    @Synchronized
    fun takenAway() {
        takenAway++
        news = true
    }

    /** What is known by now, the most pressed first, or null when that has been told already. */
    @Synchronized
    fun news(): List<String>? {
        if (!news) return null
        news = false
        val lines = names.indices.mapNotNull { button -> held[button]?.let { button to it.sum() } }
            .sortedByDescending { it.second }.map { (button, count) ->
                "${names[button]} $count times, middle hold ${middle(button, count)} ms, shortest ${shortest[button]}, " +
                    "${nearEdge[button]} from near an edge"
            }
        return if (takenAway == 0) lines else listOf("Android took the fingers away $takenAway times") + lines
    }

    /** As many presses were shorter than this as were longer. */
    private fun middle(button: Int, count: Int): String {
        val all = held[button]!!
        var passed = 0
        val step = all.indices.first { step ->
            passed += all[step]
            passed * 2 >= count
        }
        return if (step == STEPS - 1) "over ${step * STEP}" else "${maxOf(shortest[button], step * STEP.toLong())}"
    }

    private companion object {
        const val STEP = 4
        const val STEPS = 251
    }
}
