import app.gamedeck.light.Packed

/** Writes Valve's binary settings, for the tests: a group is a list of pairs, all else is a text or a number. */
fun tree(name: String, vararg inside: Pair<String, Any>): ByteArray = Packed().byte(0).word(name).group(inside.toList()).byte(8).done()

private fun Packed.word(text: String) = raw(text.toByteArray()).byte(0)

private fun Packed.group(inside: List<Pair<String, Any>>): Packed {
    for ((name, value) in inside) {
        when (value) {
            is Int -> byte(2).word(name).int(value)
            is List<*> -> {
                @Suppress("UNCHECKED_CAST")
                byte(0).word(name).group(value as List<Pair<String, Any>>)
            }
            else -> byte(1).word(name).word(value.toString())
        }
    }
    return byte(8)
}

/** What Steam would list for the tests' game: two numbers and three achievements, of which ten wins are one. */
val SCHEMA = tree(
    "12340",
    "gamename" to "A test",
    "stats" to listOf(
        "1" to listOf("type_int" to 1, "name" to "wins", "default" to "0"),
        "2" to listOf("type" to "FLOAT", "name" to "distance", "default" to "0.5"),
        "3" to listOf(
            "type" to "ACHIEVEMENTS",
            "bits" to listOf(
                "0" to listOf("bit" to 0, "name" to "FIRST", "display" to shown("The first", "0")),
                "1" to listOf("bit" to 1, "name" to "SECOND", "display" to shown("The second", "1")),
                "2" to listOf(
                    "bit" to 2, "name" to "TENTH", "display" to shown("Ten wins", "0"),
                    "progress" to listOf(
                        "min_val" to "0", "max_val" to "10",
                        "value" to listOf("operation" to "statvalue", "operand1" to "wins"),
                    ),
                ),
            ),
        ),
    ),
)

private fun shown(title: String, hidden: String) = listOf(
    "name" to listOf("english" to title, "german" to "$title (de)"),
    "desc" to listOf("english" to "Words"),
    "hidden" to hidden,
    "icon" to "one.jpg",
    "icon_gray" to "two.jpg",
)
