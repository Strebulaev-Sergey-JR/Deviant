package app.gamedeck.light

import java.util.concurrent.ScheduledExecutorService
import java.util.concurrent.TimeUnit

/**
 * Brings what a game stores to Steam. An achievement goes at once; numbers, which some games store
 * every second, go together after a while, so that Steam hears from a phone no more than from a PC.
 */
class StatsPost(
    private val book: StatsBook,
    private val thread: ScheduledExecutorService,
    private val send: (StatsBook.Letter, (Answer) -> Unit) -> Unit,
    private val refresh: (done: (Boolean) -> Unit) -> Unit,
    private val stored: (outcome: Int, unlocked: List<String>) -> Unit,
) {
    /** What Steam says to a letter. [stale] is for one that builds on a state Steam no longer has. */
    class Answer(val outcome: Int, val checksum: Int = 0, val refused: Map<Int, Int> = emptyMap(), val stale: Boolean = false)

    private var last = now() - SPACE
    private var waiting = false
    private var busy = false
    private var again = false

    /** To be called on [thread], like all else here. */
    fun changed() {
        val letter = book.letter()
        if (letter == null) {
            // Nothing new: Steam has it all.
            stored(Outcome.OK, emptyList())
            return
        }
        if (busy) again = true else plan(if (letter.unlocked.isNotEmpty()) SHORT else SPACE)
    }

    /** Everything that is left, now: the game ends, or Steam is back. */
    fun flush() {
        if (busy) again = true else if (book.unsent) post(second = false)
    }

    private fun plan(space: Long) {
        val wait = last + space - now()
        if (wait <= 0) return post(second = false)
        // An achievement does not wait behind the numbers.
        if (waiting && space == SPACE) return
        waiting = true
        thread.schedule({ if (!busy && book.unsent) post(second = false) }, wait, TimeUnit.MILLISECONDS)
    }

    private fun post(second: Boolean) {
        val letter = book.letter() ?: return
        busy = true
        waiting = false
        last = now()
        send(letter) { answer -> thread.execute { answered(letter, answer, second) } }
    }

    private fun answered(letter: StatsBook.Letter, answer: Answer, second: Boolean) {
        busy = false
        if (answer.stale && !second) {
            busy = true
            refresh { fresh ->
                thread.execute {
                    busy = false
                    if (fresh) post(second = true)
                }
            }
            return
        }
        // Without an answer it all stays in the book, and goes when Steam is back.
        if (answer.outcome != Outcome.OK) {
            if (answer.outcome != Outcome.NO_CONNECTION) stored(answer.outcome, emptyList())
            return
        }
        book.stored(letter, answer.checksum, answer.refused)
        stored(if (answer.refused.isEmpty()) Outcome.OK else Outcome.INVALID, if (answer.refused.isEmpty()) letter.unlocked else emptyList())
        if (again) {
            again = false
            if (book.unsent) plan(SPACE)
        }
    }

    private fun now() = System.nanoTime() / 1_000_000

    private companion object {
        const val SPACE = 30_000L
        const val SHORT = 1_000L
    }
}
