package app.gamedeck.steam

import android.net.Uri

/**
 * A message as it is shown: Steam writes stickers, pictures and faces into the text as marks. Only
 * Steam's own addresses are fetched by themselves; any other stays a link to press.
 */
class Rich(val text: String, val picture: String? = null, val small: Boolean = false, val name: String? = null) {
    companion object {
        private const val ECONOMY = "https://community.akamai.steamstatic.com/economy"

        // Sent live, a sticker comes as a command.
        private val STICKER = Regex("""\[sticker\s+type="([^"]+)"[^\]]*\](?:\[/sticker\])?|^/sticker (.+)$""")
        private val FACE = Regex("""\[emoticon\]([A-Za-z0-9_]+)\[/emoticon\]|\u02D0([A-Za-z0-9_]+)\u02D0""")
        private val IMAGE = Regex("""\[img\s+src=([^\]\s]+)[^\]]*\](?:\[/img\])?|\[img\]([^\[]+)\[/img\]""")
        private val UPLOAD = Regex("""https://(?:images\.steamusercontent\.com|steamuserimages-a\.akamaihd\.net)/ugc/[^\s\[\]]+""")
        private val ADDRESS = Regex("""\[url=([^\]]+)\]([^\[]*)\[/url\]""")
        private val STEAMS = Regex("""https://[^/]*(?:steamusercontent\.com|steamstatic\.com|steamuserimages-a\.akamaihd\.net)/.*""")

        fun of(message: String): Rich {
            val whole = message.trim()
            STICKER.find(whole)?.let {
                val name = it.groupValues[1].ifEmpty { it.groupValues[2] }
                return Rich(whole.removeRange(it.range).trim(), "$ECONOMY/sticker/${Uri.encode(name)}", name = name)
            }
            FACE.matchEntire(whole)?.let {
                val name = it.groupValues[1].ifEmpty { it.groupValues[2] }
                return Rich("", "$ECONOMY/emoticonlarge/$name", small = true, name = name)
            }
            val words = ADDRESS.replace(whole) {
                val (address, label) = it.destructured
                if (label.isBlank() || label == address) address else "$label $address"
            }
            val marked = IMAGE.find(words)
            val address = marked?.let { it.groupValues[1].ifEmpty { it.groupValues[2] } }
                ?: UPLOAD.find(words)?.value
            if (address == null || !STEAMS.matches(address)) return Rich(named(words))
            return Rich(named(words.removeRange((marked?.range ?: UPLOAD.find(words)!!.range)).trim()), address)
        }

        /** A face among words is shown by its name. */
        private fun named(words: String) = FACE.replace(words) { ":${it.groupValues[1].ifEmpty { it.groupValues[2] }}:" }
    }
}
