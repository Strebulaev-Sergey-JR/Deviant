package app.gamedeck

import android.content.Context

/** The games the player marked, to find them at once. */
object Favorites {
    private fun prefs(context: Context) = context.getSharedPreferences("favorites", Context.MODE_PRIVATE)

    fun all(context: Context): Set<Int> = prefs(context).all.keys.mapNotNull { it.toIntOrNull() }.toSet()

    fun set(context: Context, appId: Int, on: Boolean) {
        val edit = prefs(context).edit()
        if (on) edit.putBoolean("$appId", true) else edit.remove("$appId")
        edit.apply()
    }
}
