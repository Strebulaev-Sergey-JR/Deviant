package app.gamedeck

import android.content.Context
import android.os.SystemClock
import app.gamedeck.play.Facts
import app.gamedeck.play.GameActivity
import app.gamedeck.play.GameSettings
import app.gamedeck.play.Programs
import app.gamedeck.play.Scripts
import java.io.File
import java.io.IOException

/**
 * Asks Deviant's own engine for C#, see native/clr, whether it could run the games on this phone. It
 * is only asked, for a report: every game is started with the engine that it came with.
 */
object CSharp {
    private const val CHECK = "clr-prepare.exe"

    /** It ends by itself after fifteen minutes. */
    private const val LONGEST = 16 * 60_000L

    /** What is known of a game. It has to be there before it is asked for. */
    private fun folder(context: Context, appId: Int) = File(context.filesDir, "csharp/$appId")

    fun forget(context: Context, appId: Int) {
        folder(context, appId).deleteRecursively()
    }

    /**
     * Not for the main thread. It ends early when a game is started or when nobody is [watched] by it
     * any more: it takes minutes, and the phone has better things to do.
     */
    fun check(context: Context, watched: () -> Boolean, show: (String) -> Unit) {
        val games = Games.onPhone(context).complete.sorted().mapNotNull { appId -> scripts(context, appId)?.let { appId to it } }
        val own = File(context.cacheDir, "csharp")
        // An earlier one may have been cut off, and be of an earlier version of the app.
        own.deleteRecursively()
        try {
            for ((appId, scripts) in games) {
                val name = "${scripts.name} ($appId)"
                show("$name: ${context.getString(R.string.step_csharp)}")
                val said = ask(context, own, scripts, folder(context, appId)) { !watched() || GameActivity.running(context) }
                show("$name: ${said ?: context.getString(R.string.csharp_left)}")
                if (said == null) return
            }
        } finally {
            own.deleteRecursively()
        }
    }

    private fun scripts(context: Context, appId: Int): Scripts? {
        // What Play starts comes first. It may be a small program that only starts the game.
        val first = Programs.choose(context, appId, GameSettings.load(context, appId))?.program
        val others = Facts.of(context, appId).programs.map { File(Games.folder(context, appId), it) }
        return (listOfNotNull(first) + others).firstNotNullOfOrNull { Scripts.of(it) }
    }

    /**
     * What came of it for one game, or null when it was [left] in the middle. A game that starts
     * meanwhile waits for its turn, and gets it once nothing of this runs any more: none of its
     * programs may come upon Windows as it is set up here.
     */
    private fun ask(context: Context, own: File, scripts: Scripts, folder: File, left: () -> Boolean): String? =
        Ready.alone(context, {}) {
            if (left()) return@alone null
            unpack(context, own)
            folder.mkdirs()
            val verdict = File(folder, "verdict")
            verdict.delete()
            // Wine takes ours in place of the game's by this, and only in this one run.
            val wine = Wine(
                context,
                mapOf("WINEDLLPATH" to own.path, "WINEDLLOVERRIDES" to "${Wine.OVERRIDES};*${Scripts.ENGINE.removeSuffix(".dll")}=b"),
            )
            val until = SystemClock.elapsedRealtime() + LONGEST
            var wasLeft = false
            try {
                val ended = wine.watch(
                    listOf(File(own, CHECK), scripts.engine, scripts.code, scripts.player, folder).map { Wine.windowsPath(it) },
                ) {
                    wasLeft = left()
                    wasLeft || SystemClock.elapsedRealtime() > until
                }
                if (wasLeft) null else Scripts.told(ended, read(verdict), context.getString(R.string.csharp_unfinished))
            } finally {
                wine.stop()
                // The code it has made is for starts with this engine, and there are none. And one that
                // was left says no only because it did not get further.
                folder.listFiles().orEmpty().filter { wasLeft || it.name.startsWith("code") }.forEach { it.deleteRecursively() }
            }
        }

    /** The library lies where Wine looks for those of 64-bit PCs. */
    private fun unpack(context: Context, own: File) {
        val libraries = File(own, "x86_64-windows").apply { mkdirs() }
        for ((name, target) in listOf(CHECK to File(own, CHECK), Scripts.ENGINE to File(libraries, Scripts.ENGINE))) {
            if (!target.isFile) context.assets.open("clr/$name").use { from -> target.outputStream().use { from.copyTo(it) } }
        }
    }

    private fun read(verdict: File): List<String> = try {
        verdict.readLines().filter { it.isNotBlank() }
    } catch (e: IOException) {
        emptyList()
    }
}
