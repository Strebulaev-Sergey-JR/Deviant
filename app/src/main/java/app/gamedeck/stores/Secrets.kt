package app.gamedeck.stores

/** What of a command line, or of a log that repeats it, must not be kept or sent. */
object Secrets {
    private val CODES = Regex("(-AUTH_PASSWORD=|-epicuserid=|-epicovt=)[^\\s\"]+")

    /** The player's name may have spaces in it, up to the next argument. */
    private val NAME = Regex("(-epicusername=)[^\\n\"]*?(?=\\s+-|\"|$)", RegexOption.MULTILINE)

    fun hide(text: String): String = text.replace(CODES, "$1<hidden>").replace(NAME, "$1<hidden>")
}
