package app.gamedeck.steam

/** What Steam says a computer needs, taken out of its HTML: a line each, with its label where it has one. */
object Requirements {
    data class Line(val label: String?, val value: String)

    private val BREAKS = Regex("<br\\s*/?>|</?(ul|ol|li|p|div)\\b[^>]*>|[\\r\\n]", RegexOption.IGNORE_CASE)
    private val LABELLED = Regex("^\\s*<(strong|b)>(.*?)</\\1>(.*)$", RegexOption.IGNORE_CASE)
    private val TAGS = Regex("<[^>]*>")
    private val OTHER_TAGS = Regex("<(?!/?(strong|b)>)[^>]*>", RegexOption.IGNORE_CASE)
    private val ENTITY = Regex("&(#x?[0-9a-fA-F]+|[a-z]+);")
    private val NAMED = mapOf("amp" to "&", "lt" to "<", "gt" to ">", "quot" to "\"", "apos" to "'", "nbsp" to " ", "reg" to "®", "trade" to "™", "copy" to "©")
    private val COLONS = charArrayOf(':', '：', ' ')

    private fun plain(html: String) = ENTITY.replace(html.replace(TAGS, "")) { found ->
        val name = found.groupValues[1]
        val code = when {
            name.startsWith("#x") -> name.drop(2).toIntOrNull(16)
            name.startsWith("#") -> name.drop(1).toIntOrNull()
            else -> null
        }
        if (code != null && Character.isValidCodePoint(code)) String(Character.toChars(code)) else NAMED[name] ?: found.value
    }.replace('\u00a0', ' ').trim()

    fun lines(html: String): List<Line> {
        val found = html.split(BREAKS).mapNotNull { piece ->
            val labelled = LABELLED.find(piece.replace(OTHER_TAGS, ""))
            if (labelled != null) {
                val label = plain(labelled.groupValues[2]).trimEnd(*COLONS, '*')
                val value = plain(labelled.groupValues[3]).trimStart(*COLONS)
                if (label.isEmpty() && value.isEmpty()) null else Line(label.ifEmpty { null }, value)
            } else {
                plain(piece).ifEmpty { null }?.let { Line(null, it) }
            }
        }
        // Steam heads each set with its own name, which the card has already.
        val first = found.firstOrNull() ?: return found
        val headed = first.label != null && first.value.isEmpty() || first.label == null && first.value.endsWith(":")
        val lines = ArrayList<Line>()
        for (line in found.drop(if (headed) 1 else 0)) {
            // A label whose words went to the next line.
            val last = lines.lastOrNull()
            if (line.label == null && last?.label != null && last.value.isEmpty()) lines[lines.lastIndex] = Line(last.label, line.value)
            else lines += line
        }
        return lines
    }
}
