package app.gamedeck.play

import android.app.ActivityManager
import android.content.Context
import android.content.Intent

/**
 * Room for a game on a phone with little memory: other apps that are only kept in the background
 * hold much of the room for compressed memory, which a large game needs for itself.
 */
object Room {
    /** A phone with less than this is asked for room. */
    private const val SMALL_PHONE = 5L shl 30

    /** Has Android end what other apps only keep, and says how many were asked. They start again when opened. */
    fun make(context: Context): Int {
        val manager = context.getSystemService(ActivityManager::class.java)
        val memory = ActivityManager.MemoryInfo()
        manager.getMemoryInfo(memory)
        if (memory.totalMem >= SMALL_PHONE) return 0
        val apps = context.packageManager
            .queryIntentActivities(Intent(Intent.ACTION_MAIN).addCategory(Intent.CATEGORY_LAUNCHER), 0)
            .map { it.activityInfo.packageName }
            .toSet() - context.packageName
        // Android ends only what is in the background: what the player sees, hears or types with stays.
        apps.forEach { manager.killBackgroundProcesses(it) }
        return apps.size
    }
}
