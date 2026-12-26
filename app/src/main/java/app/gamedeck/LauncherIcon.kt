package app.gamedeck

import android.app.ActivityManager
import android.content.ComponentName
import android.content.Context
import android.content.pm.PackageManager

/**
 * The icon on the home screen follows the look. Android lets an app choose only among icons it
 * ships, each an alias in the manifest, and removes the app's task, with all its screens, when the
 * one that task was started from is switched off. So it is switched only once the app has no screen
 * left: after the player closed it, not when they only went elsewhere and will come back.
 */
object LauncherIcon {
    private const val FIRST = "ThemeMidnight"

    private fun names() = Look.themes.map { "Theme${it.back}" } +
        Look.accents.map { "Accent${it.key}" }.filter { it != "AccentGreen" }

    /** A ready theme has its own icon; a mix of the player's has the mark in its colour. */
    private fun wanted(context: Context): String {
        Look.theme(context)?.let { return "Theme${it.back}" }
        val accent = Look.accent(context).key
        return if (accent == "Green") FIRST else "Accent$accent"
    }

    fun followWhenClosed(context: Context) {
        // A task that has gone meanwhile cannot be asked, and holds nothing.
        val open = context.getSystemService(ActivityManager::class.java).appTasks
            .any { task -> runCatching { task.taskInfo.numActivities }.getOrDefault(0) > 0 }
        if (open) return
        val packages = context.packageManager
        fun component(name: String) = ComponentName(context.packageName, "app.gamedeck.icon.$name")
        fun on(name: String) = when (packages.getComponentEnabledSetting(component(name))) {
            PackageManager.COMPONENT_ENABLED_STATE_ENABLED -> true
            PackageManager.COMPONENT_ENABLED_STATE_DEFAULT -> name == FIRST
            else -> false
        }
        val wanted = wanted(context)
        fun set(name: String, state: Int) =
            packages.setComponentEnabledSetting(component(name), state, PackageManager.DONT_KILL_APP)
        // The new one first: the app is never without an icon.
        if (!on(wanted)) set(wanted, PackageManager.COMPONENT_ENABLED_STATE_ENABLED)
        names().filter { it != wanted && on(it) }.forEach { set(it, PackageManager.COMPONENT_ENABLED_STATE_DISABLED) }
    }
}
