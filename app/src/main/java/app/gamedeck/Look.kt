package app.gamedeck

import android.app.Activity
import android.content.Context
import android.util.TypedValue

/** How the app looks: a background and an accent colour, chosen apart or together as a theme. */
object Look {
    class Colour(val key: String, val name: Int, val style: Int, val swatch: Int)

    class Theme(val back: String, val accent: String)

    val backs = listOf(
        Colour("Midnight", R.string.back_midnight, R.style.Back_Midnight, 0xFF253046.toInt()),
        Colour("Black", R.string.back_black, R.style.Back_Black, 0xFF1D1D21.toInt()),
        Colour("Graphite", R.string.back_graphite, R.style.Back_Graphite, 0xFF383B41.toInt()),
        Colour("Ocean", R.string.back_ocean, R.style.Back_Ocean, 0xFF194356.toInt()),
        Colour("Plum", R.string.back_plum, R.style.Back_Plum, 0xFF3F2951.toInt()),
        Colour("Forest", R.string.back_forest, R.style.Back_Forest, 0xFF264433.toInt()),
        Colour("Wine", R.string.back_wine, R.style.Back_Wine, 0xFF4A232D.toInt()),
    )

    val accents = listOf(
        Colour("Green", R.string.colour_green, R.style.Accent_Green, 0xFF3DDC84.toInt()),
        Colour("Blue", R.string.colour_blue, R.style.Accent_Blue, 0xFF57B6FF.toInt()),
        Colour("Cyan", R.string.colour_cyan, R.style.Accent_Cyan, 0xFF35E0D8.toInt()),
        Colour("Violet", R.string.colour_violet, R.style.Accent_Violet, 0xFFB69CFF.toInt()),
        Colour("Pink", R.string.colour_pink, R.style.Accent_Pink, 0xFFFF7EB6.toInt()),
        Colour("Red", R.string.colour_red, R.style.Accent_Red, 0xFFFF8585.toInt()),
        Colour("Orange", R.string.colour_orange, R.style.Accent_Orange, 0xFFFFA24C.toInt()),
        Colour("Yellow", R.string.colour_yellow, R.style.Accent_Yellow, 0xFFFFD84D.toInt()),
    )

    val themes = listOf(
        Theme("Midnight", "Green"),
        Theme("Black", "Cyan"),
        Theme("Graphite", "Orange"),
        Theme("Ocean", "Blue"),
        Theme("Plum", "Pink"),
        Theme("Forest", "Yellow"),
        Theme("Wine", "Red"),
    )

    /** A ready theme is named by its two colours: the background's and the accent's. */
    fun name(context: Context, theme: Theme): String {
        val back = backs.first { it.key == theme.back }
        val accent = accents.first { it.key == theme.accent }
        return "${context.getString(back.name)} · ${context.getString(accent.name).lowercase()}"
    }

    private fun prefs(context: Context) = context.getSharedPreferences("look", Context.MODE_PRIVATE)

    fun back(context: Context) = backs.firstOrNull { it.key == prefs(context).getString("back", null) } ?: backs.first()

    fun accent(context: Context) = accents.firstOrNull { it.key == prefs(context).getString("accent", null) } ?: accents.first()

    /** The ready theme that is on, or null for the player's own mix. */
    fun theme(context: Context) = themes.firstOrNull { it.back == back(context).key && it.accent == accent(context).key }

    fun set(context: Context, back: String = back(context).key, accent: String = accent(context).key) {
        prefs(context).edit().putString("back", back).putString("accent", accent).apply()
    }

    /** Whether Steam's pages are shown as Steam sends them rather than in the app's look. */
    fun steamOriginal(context: Context) = prefs(context).getBoolean("steamOriginal", false)

    fun setSteamOriginal(context: Context, original: Boolean) {
        prefs(context).edit().putBoolean("steamOriginal", original).apply()
    }

    /** Every screen calls this before it shows anything. */
    fun apply(activity: Activity) {
        activity.theme.applyStyle(back(activity).style, true)
        activity.theme.applyStyle(accent(activity).style, true)
        activity.window.setBackgroundDrawable(
            Aurora(
                activity.themed(R.attr.bgTop), activity.themed(R.attr.bgBottom),
                activity.themed(R.attr.accent), activity.themed(R.attr.accent2),
            ),
        )
    }
}

/** The colour the chosen theme gives to [attribute]. */
fun Context.themed(attribute: Int): Int = TypedValue().also { theme.resolveAttribute(attribute, it, true) }.data
