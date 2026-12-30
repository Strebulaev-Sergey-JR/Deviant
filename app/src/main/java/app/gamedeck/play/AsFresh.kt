package app.gamedeck.play

import android.content.Context
import app.gamedeck.Games
import java.io.File
import java.io.IOException

/**
 * A trial, not to be kept: a phone did not go off at the first start after a game was downloaded, and did at
 * later ones. So before every start as much as can be is made as it was right after the download.
 */
object AsFresh {
    private fun file(context: Context) = File(context.filesDir, "as-fresh")

    /** What a report is to say of it. */
    fun told(context: Context) = file(context).written()

    /** Throws away what deleting the game would, but for the game itself, and notes what it has changed in itself. */
    fun forget(context: Context, appId: Int) {
        SteamChoice.forget(context, appId)
        Parts.forget(context, appId)
        for (name in listOf("look", "nolight")) File(context.filesDir, "games/$appId.$name").delete()
        for (kept in listOf(File(context.filesDir, "shaders/$appId"), File(context.filesDir, "code"))) {
            kept.deleteRecursively()
            kept.mkdirs()
        }
        val folder = Games.folder(context, appId)
        val complete = Games.completed(context, appId)
        val changed = folder.walkTopDown().filter { it.isFile && it.lastModified() > complete }.toList()
        val names = changed.take(20).joinToString { "${it.relativeTo(folder).path} (${it.length()} B)" }
        file(context).writeText("Trial as after a download. Files of the game new or changed since it: ${changed.size} $names".take(1500))
    }

    /** Has Android read all of the game, so that it is in memory as after a download. */
    fun read(context: Context, appId: Int, calledOff: () -> Boolean) {
        val began = System.currentTimeMillis()
        val buffer = ByteArray(1 shl 20)
        var all = 0L
        for (each in Games.folder(context, appId).walkTopDown().filter { it.isFile }) {
            try {
                each.inputStream().use {
                    while (!calledOff()) {
                        val count = it.read(buffer)
                        if (count < 0) break
                        all += count
                    }
                }
            } catch (e: IOException) {
                // The game will say so itself.
            }
        }
        file(context).appendText("\nRead ahead: ${all shr 20} MB in ${(System.currentTimeMillis() - began) / 1000} s")
    }
}
