package app.gamedeck.play

/**
 * One go at writing down what is said: whom to ask next when a recogniser fails, and what a report is
 * to tell of it. A phone may have several recognisers, and the one it chose may be the one that fails.
 * [others] are all that are installed.
 */
class Dictation(others: List<String>) {
    /** Who is asked: null is the one the phone chose. [language] says whether the app's language is asked for. */
    data class Try(val recognizer: String?, val language: Boolean)

    /** Why it did not work, as far as the person is to be told. */
    enum class Cause { HEARD_NOTHING, NETWORK, BUSY, DENIED, LANGUAGE, OTHER }

    private val left = ArrayDeque(others)
    private val told = ArrayList<String>()

    var now = Try(null, true)
        private set
    var cause: Cause? = null
        private set

    /** Whether anything went wrong, without which there is nothing to report. */
    val troubled get() = told.isNotEmpty()

    fun note(what: String) {
        told += what
    }

    /**
     * The recogniser asked [now] gave up with [code], one of SpeechRecognizer's, while [tag] was the
     * app's language. True if there is another try, which is [now] then.
     */
    fun failed(code: Int, tag: String): Boolean {
        note("${now.recognizer ?: "the phone's recogniser"}, language ${if (now.language) tag else "its own"}: error $code")
        cause = when (code) {
            NETWORK_TIMEOUT, NETWORK -> Cause.NETWORK
            SPEECH_TIMEOUT, NO_MATCH -> Cause.HEARD_NOTHING
            AUDIO, BUSY -> Cause.BUSY
            PERMISSIONS -> Cause.DENIED
            LANGUAGE_NOT_SUPPORTED, LANGUAGE_UNAVAILABLE -> Cause.LANGUAGE
            else -> Cause.OTHER
        }
        // It listened, and there was nothing to write: another would hear no more.
        if (cause == Cause.HEARD_NOTHING) return false
        // A language it does not have is left out on a second try, which takes its own.
        if (cause == Cause.LANGUAGE && now.language) {
            now = now.copy(language = false)
            return true
        }
        now = Try(left.removeFirstOrNull() ?: return false, true)
        return true
    }

    /** What the report says, [end] being how it all came out. */
    fun told(end: String): List<String> = told + "ended: $end"

    private companion object {
        // SpeechRecognizer's numbers, written out so that this can be tried without a phone.
        const val NETWORK_TIMEOUT = 1
        const val NETWORK = 2
        const val AUDIO = 3
        const val SPEECH_TIMEOUT = 6
        const val NO_MATCH = 7
        const val BUSY = 8
        const val PERMISSIONS = 9
        const val LANGUAGE_NOT_SUPPORTED = 12
        const val LANGUAGE_UNAVAILABLE = 13
    }
}
