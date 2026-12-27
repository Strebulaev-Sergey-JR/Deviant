package android.net

/** Stands in the place of Android's, for what is checked with no phone. */
class Uri {
    companion object {
        fun encode(text: String): String = text.replace(" ", "%20")
    }
}
