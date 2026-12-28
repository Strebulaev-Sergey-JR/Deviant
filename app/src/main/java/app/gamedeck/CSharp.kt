package app.gamedeck

import android.content.Context
import android.os.SystemClock
import android.util.Log
import app.gamedeck.play.Facts
import app.gamedeck.play.GameSettings
import app.gamedeck.play.Programs
import app.gamedeck.play.Scripts
import app.gamedeck.play.Unity
import java.io.File
import java.io.IOException
import java.security.MessageDigest

/**
 * Deviant's own engine for C#, see native/clr. It runs a game made with Unity in place of the engine
 * that the game brings along: all of the game's code is translated ahead, which also tells whether
 * ours can run it. A game's own engine never runs: where ours cannot, the game does not start, so
 * that what is played is certainly played on ours. What is found out holds for this engine and these
 * files of the game.
 */
object CSharp {
    private const val CHECK = "clr-prepare.exe"

    /** It ends by itself after 45 minutes. */
    private const val LONGEST = 46 * 60_000L

    /** How many sets of saved games are kept from before ours ran a game, and how large a file of them may be. */
    private const val KEPT = 5
    private const val LARGEST_SAVE = 32L shl 20

    /** The game runs with these, and [said] is what a report is told. */
    class Launch(val variables: Map<String, String>, val said: String)

    /** Ours cannot run the game, which therefore does not start. [said] is what a report is told. */
    class Refused(message: String, val said: String) : Explained(message)

    /** Lines of the reason that are shown to the player; a report has all. */
    private const val SHOWN = 3

    private fun folder(context: Context, appId: Int) = File(context.filesDir, "csharp/$appId")

    fun forget(context: Context, appId: Int) {
        folder(context, appId).deleteRecursively()
    }

    @Volatile private var hash: String? = null

    /** Tells one build of the engine from another. */
    private fun engine(context: Context): String = hash ?: context.assets.open("clr/${Scripts.ENGINE}").use { from ->
        MessageDigest.getInstance("SHA-1").digest(from.readBytes()).joinToString("") { "%02x".format(it) }
    }.also { hash = it }

    /** The folder of what is known of a game. It begins anew with another engine or other files of the game. */
    private fun current(context: Context, appId: Int): File {
        val folder = folder(context, appId)
        val mark = File(folder, "stamp")
        val now = "${engine(context)} ${Games.completed(context, appId)}"
        if (!mark.isFile || mark.readText() != now) {
            folder.deleteRecursively()
            folder.mkdirs()
            mark.writeText(now)
        }
        return folder
    }

    /** The programs that may be the game: the one that Play starts, and others only where that one is not it. */
    private fun programs(context: Context, appId: Int): List<File> {
        val first = Programs.choose(context, appId, GameSettings.load(context, appId))?.program
        // Only one that is not made with Unity itself may be a small program that only starts the game.
        if (first != null && first.parentFile?.let { Unity.find(it, first.nameWithoutExtension + "_Data") } != null) return listOf(first)
        return listOfNotNull(first) + Facts.of(context, appId).programs.map { File(Games.folder(context, appId), it) }
    }

    private fun scripts(context: Context, appId: Int): Scripts? = programs(context, appId).firstNotNullOfOrNull { Scripts.of(it) }

    /** What was found out did not come to an end. Another version of the app tries again. */
    private fun unfinished(context: Context, folder: File): String? {
        val lines = read(File(folder, "unfinished"))
        return if (lines.firstOrNull() == version(context)) lines.drop(1).joinToString("\n") else null
    }

    private fun version(context: Context) = context.packageManager.getPackageInfo(context.packageName, 0).lastUpdateTime.toString()

    /**
     * Translates a game's code, if that was not done for this engine and these files. It takes minutes,
     * and ends early when it is [left]. [setUp] is for the library, where Windows may not have been
     * made ready since the app was updated. Not for the main thread.
     */
    fun prepare(context: Context, appId: Int, setUp: Boolean, step: (String) -> Unit, left: () -> Boolean) {
        val scripts = scripts(context, appId) ?: return
        if (setUp) Ready.make(context)
        Ready.alone(context, step) {
            val folder = current(context, appId)
            if (File(folder, "asked").isFile || unfinished(context, folder) != null || left()) return@alone
            step(context.getString(R.string.step_csharp))
            // Where the player waits for it, it is not left to the slow cores.
            ask(context, scripts, folder, setUp, left)
        }
    }

    private fun ask(context: Context, scripts: Scripts, folder: File, setUp: Boolean, left: () -> Boolean) {
        val own = unpack(context)
        val verdict = File(folder, "verdict")
        val progress = File(folder, "progress")
        for (name in listOf("verdict", "progress", "unfinished", "why")) File(folder, name).delete()
        // Wine takes ours in place of the game's by this.
        // A log of its own: in the game's one, a check that crashed would pass for a crash of the game.
        val wine = Wine(context, overrides(own), logName = "csharp.log")
        wine.log.delete()
        if (setUp) wine.prepare()
        val until = SystemClock.elapsedRealtime() + LONGEST
        var answered = false
        try {
            var wasLeft = false
            val ended = wine.watch(
                listOf(File(own, CHECK), scripts.engine, scripts.code, scripts.player, folder).map { Wine.windowsPath(it) } +
                    if (setUp) emptyList() else listOf("waited"),
            ) {
                // One that only took too long was not left: it has its answer.
                wasLeft = left()
                wasLeft || SystemClock.elapsedRealtime() > until
            }
            if (!wasLeft) {
                val lines = read(verdict)
                val told = Scripts.told(ended, lines, "the check was not finished")
                // A no of a check that got to its end stands. One that did not would take as long the
                // next time, so it is tried again only by another version of the app.
                if (ended == 0 && lines.firstOrNull() == "yes" || ended == 1 && !Scripts.unfinished(lines)) {
                    if (ended != 0) File(folder, "why").writeText(told)
                    File(folder, "asked").writeText("")
                } else {
                    val at = read(progress).joinToString("") { "\n  $it" }
                    File(folder, "unfinished").writeText("${version(context)}\n$told$at")
                }
                answered = true
            }
        } finally {
            wine.stop()
            // What was left says no only because it did not get further.
            if (!answered) folder.listFiles().orEmpty().filter { it.name.startsWith("code") || it == verdict }.forEach { it.delete() }
        }
    }

    /**
     * What a start of the game is to have, or null for a game without C#. It translates the game's code
     * first where that is still to be done. Throws [Refused] where ours cannot run the game.
     */
    fun launch(context: Context, appId: Int, step: (String) -> Unit, cancelled: () -> Boolean): Launch? {
        if (appId == 0) return null
        try {
            val scripts = scripts(context, appId)
            if (scripts == null) {
                if (programs(context, appId).any { Scripts.foreign(it) }) {
                    refuse(context, "the game needs an engine that ours does not stand for: an older one, one of 32 bits, or .NET")
                }
                return null
            }
            prepare(context, appId, false, step, cancelled)
            // Called off, and nothing to say of the game.
            if (cancelled()) return null
            val folder = current(context, appId)
            unfinished(context, folder)?.let { refuse(context, it) }
            // The engine takes its yes back when the game asks it for something that it does not have.
            val verdict = read(File(folder, "verdict"))
            if (!File(folder, "asked").isFile || verdict.firstOrNull() != "yes") {
                val why = File(folder, "why").takeIf { it.isFile }?.readText()
                refuse(context, why ?: verdict.joinToString("\n  ").ifEmpty { "the check said nothing" })
            }
            keepSaves(context, appId, scripts)
            val variables = overrides(unpack(context)) + mapOf("CLR_STORE" to Wine.windowsPath(folder), "CLR_REPORT" to "1")
            return Launch(variables, "Deviant's engine")
        } catch (e: Refused) {
            throw e
        } catch (e: Exception) {
            Log.w("Deviant", "our engine for C# could not be made ready", e)
            refuse(context, "ours could not be made ready: $e")
        }
    }

    private fun refuse(context: Context, why: String): Nothing = throw Refused(
        context.getString(R.string.error_csharp) + "\n\n" + why.lineSequence().take(SHOWN).joinToString("\n") { it.trim() },
        "not started, as ours cannot run it: $why",
    )

    private fun overrides(own: File) = mapOf(
        "WINEDLLPATH" to own.path,
        // Ours or none: the game's own is never taken.
        "WINEDLLOVERRIDES" to "${Wine.OVERRIDES};*${Scripts.ENGINE.removeSuffix(".dll")}=b",
    )

    /** The library lies where Wine looks for those of 64-bit PCs, in a folder of its own for each build. */
    private fun unpack(context: Context): File {
        val all = File(context.filesDir, "clr")
        val own = File(all, engine(context))
        all.listFiles().orEmpty().filter { it != own }.forEach { it.deleteRecursively() }
        val libraries = File(own, "x86_64-windows").apply { mkdirs() }
        for ((name, target) in listOf(CHECK to File(own, CHECK), Scripts.ENGINE to File(libraries, Scripts.ENGINE))) {
            if (target.isFile) continue
            val half = File(own, "$name.new")
            context.assets.open("clr/$name").use { from -> half.outputStream().use { from.copyTo(it) } }
            if (!half.renameTo(target)) throw IOException("$name cannot be put in place")
        }
        return own
    }

    /**
     * A copy of what a Unity game keeps for the player, from before ours runs it: saved games are the
     * player's, and whatever goes wrong with an engine must not be the end of them.
     */
    private fun keepSaves(context: Context, appId: Int, scripts: Scripts) {
        // The first two lines say who made the game and what it is called, which name the folder.
        val told = read(File(scripts.code.parentFile, "app.info"))
        if (told.size < 2) return
        val from = File(context.filesDir, "wine/prefix/drive_c/users/steamuser/AppData/LocalLow/${told[0]}/${told[1]}")
        fun files() = from.walkTopDown().filter { it.isFile && it.length() <= LARGEST_SAVE && !it.name.startsWith("Player") }
        val newest = files().maxOfOrNull { it.lastModified() } ?: return
        val all = File(context.filesDir, "saves-kept/$appId")
        val set = File(all, "$newest")
        if (set.isDirectory) return
        val half = File(all, "new")
        half.deleteRecursively()
        for (file in files()) file.copyTo(File(half, file.relativeTo(from).path))
        if (!half.renameTo(set)) return
        all.listFiles().orEmpty().sortedByDescending { it.name.toLongOrNull() ?: 0L }.drop(KEPT).forEach { it.deleteRecursively() }
    }

    private fun read(file: File): List<String> = try {
        file.readLines().filter { it.isNotBlank() }
    } catch (e: IOException) {
        emptyList()
    }
}
