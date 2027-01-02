package app.gamedeck.stores

/** What of a command line, or of a log that repeats it, must not be kept or sent. */
object Secrets {
    private val CODES = Regex("(-AUTH_PASSWORD=|-epicuserid=|-epicovt=)[^\\s\"]+")

    /** The player's name may have spaces in it, up to the next argument. */
    private val NAME = Regex("(-epicusername=)[^\\n\"]*?(?=\\s+-|\"|$)", RegexOption.MULTILINE)

    /** The same in an address, as EA's launcher is given them. */
    private val ASKED = Regex("([?&](?:AUTH_PASSWORD|epicusername|epicuserid)=)[^&\\s\"]+")

    fun hide(text: String): String = text.replace(ASKED, "$1<hidden>").replace(CODES, "$1<hidden>").replace(NAME, "$1<hidden>")
}
