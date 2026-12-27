package app.gamedeck.steam

import android.net.Uri

/** How a stretch of a message is written. */
enum class Style { SPOILER, CODE, BOLD, ITALIC, UNDERLINE, STRIKE, QUOTE, MENTION }

/** A stretch of [Rich.body] from [start] up to [end]. */
class Mark(val style: Style, val start: Int, val end: Int)

/**
 * A message as it is shown: Steam writes stickers, pictures, faces and the way words look into the
 * text as marks. Only Steam's own addresses are fetched by themselves; any other stays a link to
 * press. [text] is safe to show anywhere, with what is hidden kept hidden; [body] has all of it,
 * for the conversation, which hides the [marks] that ask for it itself.
 */
class Rich(
    val text: String,
    val picture: String? = null,
    val small: Boolean = false,
    val name: String? = null,
    val invite: Invite? = null,
    val body: String = text,
    val marks: List<Mark> = emptyList(),
    /** The faces that stand in [body] by their names, as ":name:". */
    val faces: Set<String> = emptySet(),
    /** Whether the message offers a trade. */
    val trade: Boolean = false,
) {
    companion object {
        private const val ECONOMY = "https://community.akamai.steamstatic.com/economy"
        private const val TRADES = "https://steamcommunity.com/tradeoffer"
        private const val HIDDEN = "•••"

        /** Where the picture of an emoticon is. */
        fun face(name: String) = "$ECONOMY/emoticonlarge/${Uri.encode(name)}"

        // Sent live, a sticker comes as a command.
        private val STICKER = Regex("""\[sticker\s+type="([^"]+)"[^\]]*\](?:\[/sticker\])?|^/sticker (.+)$""")
        private val FACE = Regex("""\[emoticon\]([A-Za-z0-9_]+)\[/emoticon\]|\u02D0([A-Za-z0-9_]+)\u02D0""")
        // What stands between the marks of a picture is its address once more, and is taken with them.
        private val IMAGE = Regex("""\[img\s+src="?([^\]\s"]+)"?[^\]]*\](?:[^\[]*\[/img\])?|\[img\]([^\[]+)\[/img\]""")
        private val UPLOAD = Regex("""https://(?:images\.steamusercontent\.com|steamuserimages-a\.akamaihd\.net)/ugc/[^\s\[\]]+""")
        private val ADDRESS = Regex("""\[url=([^\]]+)\]([^\[]*)\[/url\]""")
        private val STEAMS = Regex("""https://[^/]*(?:steamusercontent\.com|steamstatic\.com|steamuserimages-a\.akamaihd\.net)/.*""")

        // An invitation into a game, as Steam writes it into a conversation.
        private val INVITE = Regex("""\[(?:lobby|game)invite\b([^\]]*)\](?:\[/(?:lobby|game)invite\])?""")

        // A link with a card of its own, and an offer of a trade: what they tell of is in their attributes.
        private val CARD = Regex("""\[og\b((?:"[^"]*"|[^\]"])*)\]([\s\S]*?)\[/og\]""")
        private val TRADE = Regex("""\[tradeoffer(?:link)?\b((?:"[^"]*"|[^\]"])*)\](?:[\s\S]*?\[/tradeoffer(?:link)?\])?""")
        private val INVITED = Regex("""(\w+)="?([^"\]]*?)"?(?=\s+\w+=|\s*$)""")
        private val ATTRIBUTE = Regex("""(\w+)=(?:"([^"]*)"|([^\s\]"]+))""")

        // A mark in square brackets. Brackets that somebody typed come with a backslash before them.
        private val TAG = Regex("""(?<!\\)\[(/?)([A-Za-z][A-Za-z0-9]*)((?:"[^"]*"|[^\]\["])*)\]""")
        private val STYLES = mapOf(
            "spoiler" to Style.SPOILER, "code" to Style.CODE, "pre" to Style.CODE, "b" to Style.BOLD, "h1" to Style.BOLD,
            "h2" to Style.BOLD, "h3" to Style.BOLD, "i" to Style.ITALIC, "u" to Style.UNDERLINE, "strike" to Style.STRIKE,
            "s" to Style.STRIKE, "quote" to Style.QUOTE, "mention" to Style.MENTION,
        )

        private fun attributes(marks: String) = ATTRIBUTE.findAll(marks.trim())
            .associate { it.groupValues[1].lowercase() to it.groupValues[2].ifEmpty { it.groupValues[3] } }

        private fun invitation(marks: String): Invite? {
            // What the game is started with may have spaces in it and no quotes around it.
            val told = INVITED.findAll(marks.trim()).associate { it.groupValues[1].lowercase() to it.groupValues[2] }
            val appId = told["appid"]?.toIntOrNull() ?: return null
            val lobby = (told["lobbyid"] ?: told["lobbysteamid"])?.toLongOrNull()
            return Invite(appId, told["connect"]?.ifEmpty { null } ?: lobby?.let { "+connect_lobby $it" })
        }

        private fun offer(marks: String): String {
            val told = attributes(marks)
            val id = told["id"] ?: told["tradeofferid"]
            val partner = told["partner"]
            return when {
                id != null -> "$TRADES/${Uri.encode(id)}/"
                partner != null -> "$TRADES/new/?partner=${Uri.encode(partner)}&token=${Uri.encode(told["token"].orEmpty())}"
                else -> "https://steamcommunity.com/my/tradeoffers/"
            }
        }

        fun of(message: String): Rich {
            val whole = message.trim()
            INVITE.find(whole)?.let { found ->
                invitation(found.groupValues[1])?.let { return Rich(whole.removeRange(found.range).trim(), invite = it) }
            }
            STICKER.find(whole)?.let {
                val name = it.groupValues[1].ifEmpty { it.groupValues[2] }
                return Rich(whole.removeRange(it.range).trim(), "$ECONOMY/sticker/${Uri.encode(name)}", name = name)
            }
            FACE.matchEntire(whole)?.let {
                val name = it.groupValues[1].ifEmpty { it.groupValues[2] }
                return Rich("", face(name), small = true, name = name)
            }
            var trade = false
            var words = CARD.replace(whole) {
                val told = attributes(it.groupValues[1])
                val address = told["url"] ?: it.groupValues[2]
                val title = told["title"].orEmpty()
                if (title.isEmpty()) address else "$title\n$address"
            }
            words = TRADE.replace(words) {
                trade = true
                offer(it.groupValues[1])
            }
            words = ADDRESS.replace(words) {
                val (address, label) = it.destructured
                if (label.isBlank() || label == address) address else "$label $address"
            }
            val marked = IMAGE.find(words)
            var picture = marked?.let { it.groupValues[1].ifEmpty { it.groupValues[2] } }
            val upload = if (picture == null) UPLOAD.find(words) else null
            if (upload != null) picture = upload.value
            if (picture != null && STEAMS.matches(picture)) {
                words = words.removeRange(marked?.range ?: upload!!.range)
                // Nor is its address left where it was written beside the picture.
                val file = picture.substringBefore('?')
                words = UPLOAD.replace(words) { if (it.value.substringBefore('?') == file) "" else it.value }.trim()
            } else {
                picture = null
            }
            return written(words, picture, trade)
        }

        /** Takes the marks of how words look out of [words], and keeps where they stood. */
        private fun written(words: String, picture: String?, trade: Boolean): Rich {
            val faces = HashSet<String>()
            val named = FACE.replace(words) {
                val name = it.groupValues[1].ifEmpty { it.groupValues[2] }
                faces += name
                ":$name:"
            }.replace("[*]", "• ")
            val out = StringBuilder()
            val marks = ArrayList<Mark>()
            // What has been opened and not yet closed: its name and where it began.
            val open = ArrayList<Pair<String, Int>>()
            var at = 0
            fun plain(to: Int) = out.append(named.substring(at, to).replace("\\[", "["))
            for (tag in TAG.findAll(named)) {
                val (slash, mark, rest) = tag.destructured
                val name = mark.lowercase()
                val closing = slash.isNotEmpty()
                // Inside code all stands as it was typed.
                val code = open.lastOrNull()?.first?.let { STYLES[it] == Style.CODE } == true
                if (code && !(closing && name == open.last().first)) continue
                // A word in brackets that nothing marks as Steam's is left as it is.
                val steams = name in STYLES || rest.contains('=') || closing && open.any { it.first == name } ||
                    named.contains("[/$mark]")
                if (!steams) continue
                plain(tag.range.first)
                at = tag.range.last + 1
                if (!closing) {
                    open += name to out.length
                    // Dice and coins have nothing inside them but what came out.
                    attributes(rest)["result"]?.let { out.append(it) }
                    continue
                }
                val found = open.indexOfLast { it.first == name }
                if (found < 0) continue
                val from = open.removeAt(found).second
                STYLES[name]?.let { if (out.length > from) marks += Mark(it, from, out.length) }
            }
            plain(named.length)
            for ((name, from) in open) STYLES[name]?.let { if (out.length > from) marks += Mark(it, from, out.length) }
            val lead = out.indexOfFirst { !it.isWhitespace() }.coerceAtLeast(0)
            val body = out.toString().trim()
            val kept = marks.mapNotNull {
                val start = (it.start - lead).coerceIn(0, body.length)
                val end = (it.end - lead).coerceIn(0, body.length)
                if (end > start) Mark(it.style, start, end) else null
            }
            val safe = StringBuilder(body)
            // From the end, so that what is before keeps its place.
            var limit = body.length
            for (hidden in kept.filter { it.style == Style.SPOILER }.sortedByDescending { it.start }) {
                if (hidden.end > limit) continue
                safe.replace(hidden.start, hidden.end, HIDDEN)
                limit = hidden.start
            }
            return Rich(safe.toString(), picture, body = body, marks = kept, faces = faces, trade = trade)
        }
    }
}
